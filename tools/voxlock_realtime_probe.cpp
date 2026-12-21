#include "VoxLockRealtime.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace {

uint16_t read16(const std::vector<uint8_t>& bytes, size_t offset) {
    return static_cast<uint16_t>(bytes[offset]) | (static_cast<uint16_t>(bytes[offset + 1]) << 8);
}

uint32_t read32(const std::vector<uint8_t>& bytes, size_t offset) {
    return static_cast<uint32_t>(bytes[offset]) |
           (static_cast<uint32_t>(bytes[offset + 1]) << 8) |
           (static_cast<uint32_t>(bytes[offset + 2]) << 16) |
           (static_cast<uint32_t>(bytes[offset + 3]) << 24);
}

void write16(std::ofstream& out, uint16_t value) {
    const uint8_t bytes[2] = { static_cast<uint8_t>(value & 0xff), static_cast<uint8_t>((value >> 8) & 0xff) };
    out.write(reinterpret_cast<const char*>(bytes), 2);
}

void write32(std::ofstream& out, uint32_t value) {
    const uint8_t bytes[4] = {
        static_cast<uint8_t>(value & 0xff),
        static_cast<uint8_t>((value >> 8) & 0xff),
        static_cast<uint8_t>((value >> 16) & 0xff),
        static_cast<uint8_t>((value >> 24) & 0xff),
    };
    out.write(reinterpret_cast<const char*>(bytes), 4);
}

bool readWav(const std::string& path, std::vector<float>& samples, uint32_t& sampleRate, std::string& error) {
    std::ifstream in(path, std::ios::binary);
    if (!in) { error = "cannot open " + path; return false; }
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (bytes.size() < 44 || std::memcmp(bytes.data(), "RIFF", 4) != 0 || std::memcmp(bytes.data() + 8, "WAVE", 4) != 0) {
        error = "not a RIFF/WAVE file: " + path;
        return false;
    }
    uint16_t format = 0;
    uint16_t channels = 0;
    uint16_t bits = 0;
    sampleRate = 0;
    size_t dataOffset = 0;
    size_t dataSize = 0;
    size_t offset = 12;
    while (offset + 8 <= bytes.size()) {
        const std::string id(reinterpret_cast<const char*>(bytes.data() + offset), 4);
        const uint32_t size = read32(bytes, offset + 4);
        const size_t payload = offset + 8;
        if (payload + size > bytes.size()) break;
        if (id == "fmt " && size >= 16) {
            format = read16(bytes, payload);
            channels = read16(bytes, payload + 2);
            sampleRate = read32(bytes, payload + 4);
            bits = read16(bytes, payload + 14);
        } else if (id == "data") {
            dataOffset = payload;
            dataSize = size;
        }
        offset = payload + size + (size & 1u);
    }
    if (dataOffset == 0 || dataSize == 0 || channels != 1) { error = "unsupported WAV"; return false; }
    if (format == 1 && bits == 16) {
        const size_t count = dataSize / 2;
        samples.resize(count);
        for (size_t i = 0; i < count; ++i) samples[i] = static_cast<float>(static_cast<int16_t>(read16(bytes, dataOffset + i * 2))) / 32768.0f;
        return true;
    }
    if (format == 3 && bits == 32) {
        const size_t count = dataSize / 4;
        samples.resize(count);
        std::memcpy(samples.data(), bytes.data() + dataOffset, count * sizeof(float));
        return true;
    }
    error = "unsupported WAV format";
    return false;
}

bool writeWav(const std::string& path, const std::vector<float>& samples, uint32_t sampleRate, std::string& error) {
    std::ofstream out(path, std::ios::binary);
    if (!out) { error = "cannot write " + path; return false; }
    const uint32_t dataBytes = static_cast<uint32_t>(samples.size() * sizeof(float));
    out.write("RIFF", 4);
    write32(out, 36 + dataBytes);
    out.write("WAVE", 4);
    out.write("fmt ", 4);
    write32(out, 16);
    write16(out, 3);
    write16(out, 1);
    write32(out, sampleRate);
    write32(out, sampleRate * 4);
    write16(out, 4);
    write16(out, 32);
    out.write("data", 4);
    write32(out, dataBytes);
    out.write(reinterpret_cast<const char*>(samples.data()), dataBytes);
    return static_cast<bool>(out);
}

} // namespace

int main(int argc, char** argv) {
    std::string models, enrollPath, inputPath, outputPath;
    int blockSize = 512;
    int paceMs = 2;
    bool leftOnlyStereo = false;
    bool inPlace = false;
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string key = argv[i];
        if (key == "--models") models = argv[i + 1];
        else if (key == "--enroll") enrollPath = argv[i + 1];
        else if (key == "--in") inputPath = argv[i + 1];
        else if (key == "--out") outputPath = argv[i + 1];
        else if (key == "--block") blockSize = std::stoi(argv[i + 1]);
        else if (key == "--pace-ms") paceMs = std::stoi(argv[i + 1]);
        else if (key == "--left-only-stereo") leftOnlyStereo = true;
        else if (key == "--in-place") inPlace = true;
    }
    if (models.empty() || enrollPath.empty() || inputPath.empty() || outputPath.empty()) {
        std::cerr << "usage: voxlock_realtime_probe --models DIR --enroll 16k.wav --in 48k.wav --out out.wav [--block N] [--pace-ms N]\n";
        return 2;
    }
    std::string error;
    std::vector<float> input;
    uint32_t sampleRate = 0;
    if (!readWav(inputPath, input, sampleRate, error)) { std::cerr << error << "\n"; return 1; }
    if (sampleRate != 48000) { std::cerr << "realtime probe requires 48 kHz input\n"; return 1; }
    dfvst::VoxLockRealtime realtime;
    if (!realtime.prepare(models, enrollPath)) { std::cerr << "prepare: " << realtime.lastError() << "\n"; return 1; }
    std::vector<float> output;
    output.reserve(input.size() + 4096);
    const auto start = std::chrono::steady_clock::now();
    for (size_t offset = 0; offset < input.size(); offset += static_cast<size_t>(blockSize)) {
        const int count = static_cast<int>(std::min(static_cast<size_t>(blockSize), input.size() - offset));
        std::array<float, 2048> blockOut {};
        std::array<float, 2048> blockOutRight {};
        std::array<float, 2048> silence {};
        float* outPtr = blockOut.data();
        float* outRightPtr = blockOutRight.data();
        if (inPlace) {
            for (int i = 0; i < count; ++i) outPtr[i] = input[offset + static_cast<size_t>(i)];
            const float* inPlaceInput = outPtr;
            realtime.processBlock(&inPlaceInput, &outPtr, count, 1);
        } else {
            const float* inPtr = input.data() + offset;
            if (leftOnlyStereo) {
                const float* stereoInputs[2] = { inPtr, silence.data() };
                float* stereoOutputs[2] = { outPtr, outRightPtr };
                realtime.processBlock(stereoInputs, stereoOutputs, count, 2);
            } else {
                realtime.processBlock(&inPtr, &outPtr, count, 1);
            }
        }
        output.insert(output.end(), blockOut.begin(), blockOut.begin() + count);
        if (paceMs > 0) std::this_thread::sleep_for(std::chrono::milliseconds(paceMs));
    }
    std::vector<float> tail;
    if (!realtime.flushAndDrain(tail)) {
        std::cerr << "flushAndDrain: " << realtime.lastError() << " workerErrors=" << realtime.stats().workerErrors << "\n";
        return 1;
    }
    output.insert(output.end(), tail.begin(), tail.end());
    const auto stats = realtime.stats();
    realtime.shutdown();
    const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    if (!writeWav(outputPath, output, 48000, error)) { std::cerr << error << "\n"; return 1; }
    size_t leadZeros = 0;
    while (leadZeros < output.size() && std::fabs(output[leadZeros]) < 1e-9f) ++leadZeros;
    std::cout << "in=" << input.size() << " out=" << output.size() << " tail=" << tail.size()
              << " lead_zeros=" << leadZeros << " queued=" << stats.blocksQueued
              << " dropped=" << stats.blocksDropped << " underrun=" << stats.underrunSamples
              << " worker_errors=" << stats.workerErrors << " wall_s=" << wall << "\n";
    return 0;
}
