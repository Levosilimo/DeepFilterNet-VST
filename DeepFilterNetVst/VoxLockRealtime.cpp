#include "VoxLockRealtime.h"

#include "VoxLockEngine.h"

#include <algorithm>
#include <array>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <thread>

namespace dfvst {

namespace {

constexpr size_t kJobCapacity = 16;
constexpr size_t kOutputCapacity = 48000 * 2;

struct JobBlock {
    std::array<float, VoxLockRealtime::kBlockSamples> samples {};
    size_t count = VoxLockRealtime::kBlockSamples;
};

uint16_t read16(const std::vector<uint8_t>& bytes, size_t offset) {
    return static_cast<uint16_t>(bytes[offset]) | (static_cast<uint16_t>(bytes[offset + 1]) << 8);
}

uint32_t read32(const std::vector<uint8_t>& bytes, size_t offset) {
    return static_cast<uint32_t>(bytes[offset]) |
           (static_cast<uint32_t>(bytes[offset + 1]) << 8) |
           (static_cast<uint32_t>(bytes[offset + 2]) << 16) |
           (static_cast<uint32_t>(bytes[offset + 3]) << 24);
}

bool readEnrollmentWav16k(const std::string& path, std::vector<float>& samples, std::string& error) {
    std::ifstream in(path, std::ios::binary);
    if (!in) { error = "cannot open enrollment WAV: " + path; return false; }
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (bytes.size() < 44 || std::memcmp(bytes.data(), "RIFF", 4) != 0 || std::memcmp(bytes.data() + 8, "WAVE", 4) != 0) {
        error = "enrollment is not a RIFF/WAVE file: " + path;
        return false;
    }
    uint16_t format = 0;
    uint16_t channels = 0;
    uint16_t bits = 0;
    uint32_t sampleRate = 0;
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
    if (sampleRate != 16000 || channels != 1) {
        error = "enrollment must be 16 kHz mono WAV: " + path;
        return false;
    }
    if (format == 1 && bits == 16) {
        const size_t count = dataSize / 2;
        samples.resize(count);
        for (size_t i = 0; i < count; ++i) {
            samples[i] = static_cast<float>(static_cast<int16_t>(read16(bytes, dataOffset + i * 2))) / 32768.0f;
        }
        return true;
    }
    if (format == 3 && bits == 32) {
        const size_t count = dataSize / 4;
        samples.resize(count);
        std::memcpy(samples.data(), bytes.data() + dataOffset, count * sizeof(float));
        return true;
    }
    error = "unsupported enrollment WAV format";
    return false;
}

} // namespace

struct VoxLockRealtime::Impl {
    std::string modelDir;
    std::string enrollmentPath;
    std::string error;

    std::atomic<bool> workerStarted { false };
    std::atomic<bool> stopRequested { false };
    std::atomic<bool> flushRequested { false };
    std::atomic<bool> flushDone { false };
    std::atomic<bool> workerReady { false };
    std::atomic<bool> workerError { false };

    std::array<JobBlock, kJobCapacity> jobs {};
    std::atomic<size_t> jobWrite { 0 };
    std::atomic<size_t> jobRead { 0 };

    std::array<float, kOutputCapacity> outputRing {};
    std::atomic<size_t> outWrite { 0 };
    std::atomic<size_t> outRead { 0 };
    size_t prefillSamples = VoxLockRealtime::kPrefillNoAirSamples;

    std::array<float, kBlockSamples> inAccum {};
    size_t inFill = 0;

    std::atomic<uint64_t> blocksQueued { 0 };
    std::atomic<uint64_t> blocksDropped { 0 };
    std::atomic<uint64_t> inputSamples { 0 };
    std::atomic<uint64_t> outputSamples { 0 };
    std::atomic<uint64_t> underrunSamples { 0 };
    std::atomic<uint64_t> workerErrors { 0 };

    std::thread worker;

    void wakeWorker() { std::this_thread::yield(); }

    bool appendOutput(const std::vector<float>& samples) {
        for (float value : samples) {
            while (outWrite.load(std::memory_order_relaxed) - outRead.load(std::memory_order_acquire) >= kOutputCapacity - 1) {
                if (stopRequested.load(std::memory_order_acquire)) return false;
                std::this_thread::sleep_for(std::chrono::microseconds(100));
            }
            const size_t index = outWrite.load(std::memory_order_relaxed) % kOutputCapacity;
            outputRing[index] = value;
            outWrite.fetch_add(1, std::memory_order_release);
        }
        return true;
    }

    void runWorker(std::unique_ptr<VoxLockEngine> engine) {
        workerReady.store(true, std::memory_order_release);
        std::vector<float> produced;
        while (!stopRequested.load(std::memory_order_acquire)) {
            bool did = false;
            const size_t writeIndex = jobWrite.load(std::memory_order_acquire);
            const size_t readIndex = jobRead.load(std::memory_order_relaxed);
            if (readIndex < writeIndex) {
                const JobBlock block = jobs[readIndex % kJobCapacity];
                jobRead.fetch_add(1, std::memory_order_release);
                produced.clear();
                if (!engine->push48k(block.samples.data(), block.count, produced)) {
                    error = engine->lastError();
                    workerError.store(true, std::memory_order_release);
                    workerErrors.fetch_add(1, std::memory_order_relaxed);
                } else if (!appendOutput(produced)) {
                    break;
                }
                did = true;
            }
            if (!did && flushRequested.exchange(false, std::memory_order_acq_rel)) {
                produced.clear();
                if (!engine->flush48k(produced)) {
                    error = engine->lastError();
                    workerError.store(true, std::memory_order_release);
                    workerErrors.fetch_add(1, std::memory_order_relaxed);
                } else if (!appendOutput(produced)) {
                    break;
                }
                flushDone.store(true, std::memory_order_release);
            }
            if (!did) std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
    }
};

VoxLockRealtime::VoxLockRealtime() : impl_(new Impl()) {}

VoxLockRealtime::~VoxLockRealtime() {
    shutdown();
}

bool VoxLockRealtime::prepare(const std::string& modelDir, const std::string& enrollmentWav16k) {
    shutdown();
    impl_->modelDir = modelDir;
    impl_->enrollmentPath = enrollmentWav16k;
    impl_->error.clear();
    impl_->jobWrite.store(0);
    impl_->jobRead.store(0);
    impl_->outWrite.store(0);
    impl_->outRead.store(0);
    impl_->inFill = 0;
    impl_->blocksQueued.store(0);
    impl_->blocksDropped.store(0);
    impl_->inputSamples.store(0);
    impl_->outputSamples.store(0);
    impl_->underrunSamples.store(0);
    impl_->workerErrors.store(0);
    impl_->stopRequested.store(false);
    impl_->flushRequested.store(false);
    impl_->flushDone.store(false);
    impl_->workerReady.store(false);
    impl_->workerError.store(false);

    std::vector<float> enrollment;
    if (!readEnrollmentWav16k(enrollmentWav16k, enrollment, impl_->error)) return false;
    auto engine = std::make_unique<VoxLockEngine>(modelDir);
    if (!engine->ready()) {
        impl_->error = "engine init error: " + engine->lastError();
        return false;
    }
    impl_->prefillSamples = engine->airReady() ? kPrefillAirSamples : kPrefillNoAirSamples;
    std::fill(impl_->outputRing.begin(), impl_->outputRing.begin() + impl_->prefillSamples, 0.0f);
    impl_->outWrite.store(impl_->prefillSamples, std::memory_order_relaxed);
    if (!engine->enroll(enrollment.data(), enrollment.size())) {
        impl_->error = "enroll error: " + engine->lastError();
        return false;
    }
    try {
        impl_->worker = std::thread(&Impl::runWorker, impl_.get(), std::move(engine));
    } catch (const std::exception& e) {
        impl_->error = std::string("worker start failed: ") + e.what();
        return false;
    }
    impl_->workerStarted.store(true);
    for (int wait = 0; wait < 5000 && !impl_->workerReady.load(std::memory_order_acquire); ++wait) {
        std::this_thread::sleep_for(std::chrono::microseconds(100));
    }
    if (!impl_->workerReady.load(std::memory_order_acquire)) {
        impl_->error = "worker did not start";
        return false;
    }
    return true;
}

void VoxLockRealtime::shutdown() {
    if (!impl_) return;
    impl_->stopRequested.store(true, std::memory_order_release);
    if (impl_->worker.joinable()) impl_->worker.join();
    impl_->workerStarted.store(false);
}

bool VoxLockRealtime::ready() const {
    return impl_ && impl_->workerStarted.load() && impl_->workerReady.load() && !impl_->workerError.load() && impl_->error.empty();
}

const std::string& VoxLockRealtime::lastError() const { return impl_->error; }
const std::string& VoxLockRealtime::enrollmentPath() const { return impl_->enrollmentPath; }

void VoxLockRealtime::processBlock(const float* const* inputs, float* const* outputs, int numSamples, int numChannels) {
    if (!outputs || numChannels <= 0 || numSamples <= 0) return;
    if (!ready()) {
        for (int ch = 0; ch < numChannels; ++ch) {
            if (outputs[ch]) std::fill(outputs[ch], outputs[ch] + numSamples, 0.0f);
        }
        return;
    }
    impl_->inputSamples.fetch_add(static_cast<uint64_t>(numSamples), std::memory_order_relaxed);
    int activeChannel = 0;
    if (numChannels > 1 && inputs) {
        double energy0 = 0.0;
        double energy1 = 0.0;
        for (int i = 0; i < numSamples; ++i) {
            if (inputs[0]) energy0 += static_cast<double>(inputs[0][i]) * inputs[0][i];
            if (inputs[1]) energy1 += static_cast<double>(inputs[1][i]) * inputs[1][i];
        }
        if (energy1 > energy0) activeChannel = 1;
    }
    for (int i = 0; i < numSamples; ++i) {
        const float mono = (inputs && inputs[activeChannel]) ? inputs[activeChannel][i] : 0.0f;
        impl_->inAccum[impl_->inFill++] = mono;
        if (impl_->inFill == kBlockSamples) {
            const size_t writeIndex = impl_->jobWrite.load(std::memory_order_relaxed);
            const size_t readIndex = impl_->jobRead.load(std::memory_order_acquire);
            if (writeIndex - readIndex < kJobCapacity) {
                impl_->jobs[writeIndex % kJobCapacity].samples = impl_->inAccum;
                impl_->jobs[writeIndex % kJobCapacity].count = kBlockSamples;
                impl_->jobWrite.fetch_add(1, std::memory_order_release);
                impl_->blocksQueued.fetch_add(1, std::memory_order_relaxed);
                impl_->wakeWorker();
            } else {
                impl_->blocksDropped.fetch_add(1, std::memory_order_relaxed);
            }
            impl_->inFill = 0;
        }
        float sample = 0.0f;
        const size_t readIndex = impl_->outRead.load(std::memory_order_relaxed);
        const size_t writeIndex = impl_->outWrite.load(std::memory_order_acquire);
        if (readIndex < writeIndex) {
            sample = impl_->outputRing[readIndex % kOutputCapacity];
            impl_->outRead.fetch_add(1, std::memory_order_release);
            impl_->outputSamples.fetch_add(1, std::memory_order_relaxed);
        } else {
            impl_->underrunSamples.fetch_add(1, std::memory_order_relaxed);
        }
        for (int ch = 0; ch < numChannels; ++ch) {
            if (outputs[ch]) outputs[ch][i] = sample;
        }
    }
}

bool VoxLockRealtime::flushAndDrain(std::vector<float>& tail, int timeoutMs) {
    if (!impl_ || !impl_->workerStarted.load()) return false;
    if (impl_->inFill > 0) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        while (impl_->jobWrite.load(std::memory_order_acquire) - impl_->jobRead.load(std::memory_order_acquire) >= kJobCapacity) {
            if (std::chrono::steady_clock::now() >= deadline) return false;
            std::this_thread::sleep_for(std::chrono::microseconds(100));
        }
        const size_t writeIndex = impl_->jobWrite.load(std::memory_order_relaxed);
        impl_->jobs[writeIndex % kJobCapacity].samples = impl_->inAccum;
        impl_->jobs[writeIndex % kJobCapacity].count = impl_->inFill;
        impl_->jobWrite.fetch_add(1, std::memory_order_release);
        impl_->inFill = 0;
    }
    impl_->flushDone.store(false, std::memory_order_release);
    impl_->flushRequested.store(true, std::memory_order_release);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    while (!impl_->flushDone.load(std::memory_order_acquire)) {
        if (impl_->workerError.load(std::memory_order_acquire)) return false;
        if (std::chrono::steady_clock::now() >= deadline) return false;
        std::this_thread::sleep_for(std::chrono::microseconds(100));
    }
    size_t readIndex = impl_->outRead.load(std::memory_order_relaxed);
    const size_t writeIndex = impl_->outWrite.load(std::memory_order_acquire);
    while (readIndex < writeIndex) {
        tail.push_back(impl_->outputRing[readIndex % kOutputCapacity]);
        readIndex += 1;
        impl_->outRead.store(readIndex, std::memory_order_release);
    }
    return true;
}

VoxLockRealtimeStats VoxLockRealtime::stats() const {
    VoxLockRealtimeStats result;
    result.blocksQueued = impl_->blocksQueued.load(std::memory_order_relaxed);
    result.blocksDropped = impl_->blocksDropped.load(std::memory_order_relaxed);
    result.inputSamples = impl_->inputSamples.load(std::memory_order_relaxed);
    result.outputSamples = impl_->outputSamples.load(std::memory_order_relaxed);
    result.underrunSamples = impl_->underrunSamples.load(std::memory_order_relaxed);
    result.workerErrors = impl_->workerErrors.load(std::memory_order_relaxed);
    return result;
}

} // namespace dfvst
