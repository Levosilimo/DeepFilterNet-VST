#include "VoxLockEngine.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <string>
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
    if (dataOffset == 0 || dataSize == 0) { error = "missing fmt/data chunk: " + path; return false; }
    if (channels != 1) { error = "only mono WAV is supported"; return false; }
    if (format == 1 && bits == 16) {
        const size_t count = dataSize / 2;
        samples.resize(count);
        for (size_t i = 0; i < count; ++i) {
            const int16_t v = static_cast<int16_t>(read16(bytes, dataOffset + i * 2));
            samples[i] = static_cast<float>(v) / 32768.0f;
        }
        return true;
    }
    if (format == 3 && bits == 32) {
        const size_t count = dataSize / 4;
        samples.resize(count);
        std::memcpy(samples.data(), bytes.data() + dataOffset, count * sizeof(float));
        return true;
    }
    error = "unsupported WAV format (need mono PCM16 or float32)";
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
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string key = argv[i];
        const std::string value = argv[i + 1];
        if (key == "--models") models = value;
        else if (key == "--enroll") enrollPath = value;
        else if (key == "--in") inputPath = value;
        else if (key == "--out") outputPath = value;
    }
    if (models.empty() || enrollPath.empty() || inputPath.empty() || outputPath.empty()) {
        std::cerr << "usage: voxlock_probe --models DIR --enroll 16k.wav --in 16k.wav --out out.wav\n";
        return 2;
    }
    std::string error;
    std::vector<float> enroll;
    std::vector<float> input;
    uint32_t enrollRate = 0;
    uint32_t inputRate = 0;
    if (!readWav(enrollPath, enroll, enrollRate, error) || !readWav(inputPath, input, inputRate, error)) {
        std::cerr << "wav error: " << error << "\n";
        return 1;
    }
    if (enrollRate != 16000 || (inputRate != 16000 && inputRate != 48000)) {
        std::cerr << "prototype requires 16 kHz enroll and 16/48 kHz input WAV; got enroll=" << enrollRate
                  << " in=" << inputRate << "\n";
        return 1;
    }
    dfvst::VoxLockEngine engine(models);
    if (!engine.ready()) {
        std::cerr << "engine init error: " << engine.lastError() << "\n";
        return 1;
    }
    const auto wall0 = std::chrono::steady_clock::now();
    if (!engine.enroll(enroll.data(), enroll.size())) {
        std::cerr << "enroll error: " << engine.lastError() << "\n";
        return 1;
    }
    std::vector<float> output;
    if (inputRate == 16000) {
        constexpr size_t packet = 640;
        for (size_t offset = 0; offset < input.size(); offset += packet) {
            const size_t count = std::min(packet, input.size() - offset);
            if (!engine.push(input.data() + offset, count, output)) {
                std::cerr << "push error: " << engine.lastError() << "\n";
                return 1;
            }
        }
        if (!engine.flush(output)) {
            std::cerr << "flush error: " << engine.lastError() << "\n";
            return 1;
        }
    } else {
        constexpr size_t packet = 1536;
        for (size_t offset = 0; offset < input.size(); offset += packet) {
            const size_t count = std::min(packet, input.size() - offset);
            if (!engine.push48k(input.data() + offset, count, output)) {
                std::cerr << "push48k error: " << engine.lastError() << "\n";
                return 1;
            }
        }
        if (!engine.flush48k(output)) {
            std::cerr << "flush48k error: " << engine.lastError() << "\n";
            return 1;
        }
    }
    const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - wall0).count();
    output.resize(input.size());
    if (!writeWav(outputPath, output, inputRate, error)) {
        std::cerr << "wav write error: " << error << "\n";
        return 1;
    }
    float peak = 0.0f;
    double energy = 0.0;
    for (float v : output) {
        peak = std::max(peak, std::fabs(v));
        energy += static_cast<double>(v) * v;
    }
    std::cout << "rate=" << inputRate << " hop=" << engine.hop() << " state_floats=" << engine.stateFloats()
              << " in_samples=" << input.size() << " out_samples=" << output.size()
              << " wall_s=" << wall << " rtf=" << wall / (static_cast<double>(input.size()) / static_cast<double>(inputRate))
              << " peak=" << peak << " rms=" << std::sqrt(energy / std::max<size_t>(1, output.size())) << "\n";
    return 0;
}
