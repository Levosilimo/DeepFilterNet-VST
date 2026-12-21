#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace dfvst {

struct VoxLockRealtimeStats {
    uint64_t blocksQueued = 0;
    uint64_t blocksDropped = 0;
    uint64_t inputSamples = 0;
    uint64_t outputSamples = 0;
    uint64_t underrunSamples = 0;
    uint64_t workerErrors = 0;
};

class VoxLockRealtime {
public:
    static constexpr double kHostSampleRate = 48000.0;
    static constexpr size_t kBlockSamples = 1536;
    static constexpr size_t kLatencySamples = 4668;
    static constexpr size_t kPrefillAirSamples = 3840;
    static constexpr size_t kPrefillNoAirSamples = 4608;

    VoxLockRealtime();
    ~VoxLockRealtime();

    VoxLockRealtime(const VoxLockRealtime&) = delete;
    VoxLockRealtime& operator=(const VoxLockRealtime&) = delete;

    bool prepare(const std::string& modelDir, const std::string& enrollmentWav16k);
    void shutdown();

    bool ready() const;
    const std::string& lastError() const;
    const std::string& enrollmentPath() const;

    void processBlock(const float* const* inputs, float* const* outputs, int numSamples, int numChannels);
    bool flushAndDrain(std::vector<float>& tail, int timeoutMs = 2000);
    VoxLockRealtimeStats stats() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace dfvst
