#pragma once

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

namespace dfvst {

class VoxLockEngine {
public:
    explicit VoxLockEngine(const std::string& modelDir);
    ~VoxLockEngine();

    VoxLockEngine(const VoxLockEngine&) = delete;
    VoxLockEngine& operator=(const VoxLockEngine&) = delete;

    bool ready() const;
    bool airReady() const;
    const std::string& lastError() const;
    const std::string& airError() const;

    bool enroll(const float* sample16k, size_t sampleCount);
    void reset();

    bool push(const float* input16k, size_t inputCount, std::vector<float>& output);
    bool flush(std::vector<float>& output);

    bool push48k(const float* input48k, size_t inputCount, std::vector<float>& output48k);
    bool flush48k(std::vector<float>& output48k);

    size_t hop() const;
    size_t stateFloats() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace dfvst
