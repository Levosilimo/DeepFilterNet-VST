#include "VoxLockEngine.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifdef _WIN32
#include <windows.h>
#endif

#include <onnxruntime_c_api.h>
#include "VoxLockAir.h"

namespace dfvst {

namespace {

#ifdef _WIN32
std::filesystem::path moduleDirectoryPath() {
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&moduleDirectoryPath), &module)) {
        return {};
    }
    wchar_t buffer[MAX_PATH * 4];
    const DWORD length = GetModuleFileNameW(module, buffer, static_cast<DWORD>(std::size(buffer)));
    if (length == 0 || length >= std::size(buffer)) return {};
    return std::filesystem::path(buffer).parent_path();
}

const OrtApiBase* loadOrtApiBase(void** libraryHandle, std::string& error) {
    *libraryHandle = nullptr;
    const std::filesystem::path ortPath = moduleDirectoryPath() / L"onnxruntime.dll";
    HMODULE module = LoadLibraryExW(ortPath.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!module) {
        error = "failed to load " + ortPath.string();
        return nullptr;
    }
    using GetApiBaseFn = const OrtApiBase* (ORT_API_CALL*)();
    auto getApiBase = reinterpret_cast<GetApiBaseFn>(GetProcAddress(module, "OrtGetApiBase"));
    if (!getApiBase) {
        FreeLibrary(module);
        error = "OrtGetApiBase missing in " + ortPath.string();
        return nullptr;
    }
    *libraryHandle = module;
    return getApiBase();
}

void unloadOrtApiBase(void* libraryHandle) {
    if (libraryHandle) FreeLibrary(static_cast<HMODULE>(libraryHandle));
}
#else
const OrtApiBase* loadOrtApiBase(void** libraryHandle, std::string&) {
    *libraryHandle = nullptr;
    return OrtGetApiBase();
}

void unloadOrtApiBase(void*) {}
#endif

constexpr size_t kNfft = 512;
constexpr size_t kPad = 256;
constexpr size_t kFramesPerRun = 100;
constexpr float kGain = -0.5f;
constexpr float kEnvEps = 1e-11f;
constexpr size_t kEnrollSamples = 48000;
constexpr size_t kFirTaps = 61;
constexpr size_t kFirHalf = kFirTaps / 2;
constexpr size_t kUpHistLen = (kFirTaps + 2) / 3 + 2;
constexpr size_t kStep16k = 512;
constexpr size_t kDecimFactor = 3;
constexpr size_t kAirRingCap = 8192;
constexpr size_t kAirRingMask = kAirRingCap - 1;

const char* const kChunkInputNames[] = { "wav", "enroll_n", "k", "v", "h", "c" };
const char* const kChunkOutputNames[] = { "frames", "h_out", "c_out" };
const char* const kEnrollInputNames[] = { "enroll" };
const char* const kEnrollOutputNames[] = { "enroll_n", "k", "v" };

struct TensorData {
    std::vector<int64_t> shape;
    std::vector<float> data;
};

} // namespace

struct VoxLockEngine::Impl {
    const OrtApi* api = nullptr;
    void* ortLibrary = nullptr;
    OrtEnv* ortEnv = nullptr;
    OrtMemoryInfo* memInfo = nullptr;
    OrtSession* enrollSession = nullptr;
    OrtSession* chunkSession = nullptr;

    std::string modelDir;
    std::string error;
    size_t hopSize = 256;
    bool loaded = false;
    bool enrolled = false;

    TensorData enrollN;
    TensorData k;
    TensorData v;
    TensorData h;
    TensorData c;

    std::vector<float> win2;
    std::array<float, kFirTaps> firCoeffs {};
    std::array<float, kFirTaps> splitHist {};
    size_t splitWritePos = 0;
    uint32_t downPhase = 0;
    std::array<float, kUpHistLen> upHistTse {};
    bool airReady = false;
    air::AirMaskRunner airRunner;
    std::array<float, kAirRingCap> airMixRing {};
    std::array<float, kAirRingCap> airHighRing {};
    uint64_t processed48 = 0;
    uint64_t rawLowEmitted = 0;
    std::vector<float> airMixQueue;
    std::vector<float> airHighQueue;
    std::vector<float> airLowQueue;
    std::array<float, air::kHop> airLowDelay {};
    std::string airError;
    std::vector<float> in16Buf;
    size_t in48Total = 0;
    size_t out48Total = 0;
    bool resamplerReady = false;
    std::vector<float> head;
    std::vector<float> buf;
    std::vector<float> ola;
    std::vector<float> env;
    bool bufActive = false;
    size_t dropped = 0;
    size_t nIn = 0;
    size_t nOut = 0;

    bool setError(OrtStatus* status, const char* what) {
        if (!status) return true;
        if (api) {
            const char* message = api->GetErrorMessage(status);
            error = std::string(what) + ": " + (message ? message : "unknown");
            api->ReleaseStatus(status);
        } else {
            error = std::string(what) + ": unknown error";
        }
        return false;
    }

    void setErrorText(const std::string& text) {
        error = text;
    }

    void buildResampler() {
        std::array<double, kFirTaps> coeffs {};
        const double fc = 7350.0 / 48000.0;
        const double mid = static_cast<double>(kFirHalf);
        const double denom = static_cast<double>(kFirTaps - 1);
        double sum = 0.0;
        for (size_t i = 0; i < kFirTaps; ++i) {
            const double m = static_cast<double>(i) - mid;
            const double sinc = m == 0.0 ? 2.0 * fc : std::sin(2.0 * 3.14159265358979323846 * fc * m) / (3.14159265358979323846 * m);
            const double blackman = 0.42 - 0.5 * std::cos(2.0 * 3.14159265358979323846 * static_cast<double>(i) / denom) +
                                    0.08 * std::cos(4.0 * 3.14159265358979323846 * static_cast<double>(i) / denom);
            coeffs[i] = sinc * blackman;
            sum += coeffs[i];
        }
        for (size_t i = 0; i < kFirTaps; ++i) firCoeffs[i] = static_cast<float>(coeffs[i] / sum);
        resamplerReady = true;
    }

    void resetResampler() {
        splitHist.fill(0.0f);
        splitWritePos = 0;
        downPhase = 0;
        upHistTse.fill(0.0f);
        in16Buf.clear();
        in48Total = 0;
        out48Total = 0;
        airMixRing.fill(0.0f);
        airHighRing.fill(0.0f);
        processed48 = 0;
        rawLowEmitted = 0;
        airMixQueue.clear();
        airHighQueue.clear();
        airLowQueue.clear();
        airLowDelay.fill(0.0f);
        if (airReady) airRunner.reset();
    }

    void resetSegment() {
        head.clear();
        buf.clear();
        bufActive = false;
        ola.assign(kNfft, 0.0f);
        env.assign(kNfft, 0.0f);
        dropped = 0;
        nIn = 0;
        nOut = 0;
    }

    void resetStates() {
        h.data.assign(h.data.size(), 0.0f);
        c.data.assign(c.data.size(), 0.0f);
    }

    void splitSample(float x, uint32_t phase) {
        splitHist[splitWritePos] = x;
        float low = 0.0f;
        size_t idx = splitWritePos;
        for (float c : firCoeffs) {
            low += splitHist[idx] * c;
            idx = idx == 0 ? kFirTaps - 1 : idx - 1;
        }
        const size_t centerIdx = splitWritePos >= kFirHalf ? splitWritePos - kFirHalf : splitWritePos + kFirTaps - kFirHalf;
        const float delayed = splitHist[centerIdx];
        const float high = delayed - low;
        const size_t slot = static_cast<size_t>(processed48) & kAirRingMask;
        airMixRing[slot] = delayed;
        airHighRing[slot] = high;
        processed48 += 1;
        splitWritePos += 1;
        if (splitWritePos == kFirTaps) splitWritePos = 0;
        if (phase == 0) in16Buf.push_back(low);
    }

    void upsampleSamplesRaw(const std::vector<float>& in16, std::vector<float>& out48) {
        for (float s : in16) {
            for (size_t i = kUpHistLen - 1; i >= 1; --i) upHistTse[i] = upHistTse[i - 1];
            upHistTse[0] = s;
            for (size_t phase = 0; phase < kDecimFactor; ++phase) {
                float interp = 0.0f;
                size_t tapIdx = phase;
                size_t histIdx = 0;
                while (tapIdx < kFirTaps) {
                    interp += upHistTse[histIdx] * firCoeffs[tapIdx];
                    tapIdx += kDecimFactor;
                    histIdx += 1;
                }
                out48.push_back(interp * static_cast<float>(kDecimFactor));
            }
        }
    }

    bool produceAirBlock(const float* mix, const float* low, const float* high,
                         std::array<float, air::kStep48k>& outBlock) {
        std::array<float, air::kStep48k> delayed {};
        std::array<float, air::kStep48k> neural {};
        std::memcpy(delayed.data(), airLowDelay.data(), air::kHop * sizeof(float));
        std::memcpy(delayed.data() + air::kHop, low, (air::kStep48k - air::kHop) * sizeof(float));
        std::memcpy(airLowDelay.data(), low + (air::kStep48k - air::kHop), air::kHop * sizeof(float));
        std::string err;
        const bool ok = airRunner.processStep(mix, low, high, neural.data(), err);
        if (!ok) airError = err;
        for (size_t i = 0; i < air::kStep48k; ++i) outBlock[i] = delayed[i] + (ok ? neural[i] : 0.0f);
        return ok;
    }

    bool processAirQueues(std::vector<float>& out48) {
        while (airLowQueue.size() >= air::kStep48k) {
            std::array<float, air::kStep48k> block {};
            produceAirBlock(airMixQueue.data(), airLowQueue.data(), airHighQueue.data(), block);
            out48.insert(out48.end(), block.begin(), block.end());
            out48Total += block.size();
            for (auto* q : { &airMixQueue, &airHighQueue, &airLowQueue }) {
                q->erase(q->begin(), q->begin() + static_cast<std::ptrdiff_t>(air::kStep48k));
            }
        }
        return true;
    }

    bool emitRawLow(const std::vector<float>& rawLow, std::vector<float>& out48) {
        if (!airReady) {
            out48.insert(out48.end(), rawLow.begin(), rawLow.end());
            out48Total += rawLow.size();
            rawLowEmitted += rawLow.size();
            return true;
        }
        for (float value : rawLow) {
            const int64_t m = static_cast<int64_t>(rawLowEmitted) - 30;
            float mix = 0.0f;
            float high = 0.0f;
            if (m >= 0) {
                const size_t slot = static_cast<size_t>(m) & kAirRingMask;
                mix = airMixRing[slot];
                high = airHighRing[slot];
            }
            airMixQueue.push_back(mix);
            airHighQueue.push_back(high);
            airLowQueue.push_back(value);
            rawLowEmitted += 1;
        }
        return processAirQueues(out48);
    }

    bool flushAirQueues(std::vector<float>& out48) {
        if (!airReady) return true;
        while (!airLowQueue.empty()) {
            const size_t need = in48Total > out48Total ? in48Total - out48Total : 0;
            if (need == 0) { airMixQueue.clear(); airHighQueue.clear(); airLowQueue.clear(); break; }
            std::array<float, air::kStep48k> mixBlock {};
            std::array<float, air::kStep48k> lowBlock {};
            std::array<float, air::kStep48k> highBlock {};
            const size_t n = std::min(airLowQueue.size(), air::kStep48k);
            std::memcpy(mixBlock.data(), airMixQueue.data(), n * sizeof(float));
            std::memcpy(lowBlock.data(), airLowQueue.data(), n * sizeof(float));
            std::memcpy(highBlock.data(), airHighQueue.data(), n * sizeof(float));
            std::array<float, air::kStep48k> block {};
            produceAirBlock(mixBlock.data(), lowBlock.data(), highBlock.data(), block);
            const size_t take = std::min(n, need);
            out48.insert(out48.end(), block.begin(), block.begin() + static_cast<std::ptrdiff_t>(take));
            out48Total += take;
            for (auto* q : { &airMixQueue, &airHighQueue, &airLowQueue }) {
                q->erase(q->begin(), q->begin() + static_cast<std::ptrdiff_t>(n));
            }
        }
        return true;
    }

    bool process16Chunk(std::vector<float>& out48) {
        if (in16Buf.empty()) return true;
        std::vector<float> out16;
        if (!push(in16Buf.data(), in16Buf.size(), out16)) return false;
        in16Buf.clear();
        std::vector<float> raw48;
        upsampleSamplesRaw(out16, raw48);
        return emitRawLow(raw48, out48);
    }

    static double product(const std::vector<int64_t>& shape) {
        double p = 1.0;
        for (int64_t d : shape) p *= static_cast<double>(d);
        return p;
    }

    bool readShapeAndData(OrtValue* value, TensorData& out) {
        OrtTensorTypeAndShapeInfo* info = nullptr;
        if (!setError(api->GetTensorTypeAndShape(value, &info), "GetTensorTypeAndShape")) return false;
        size_t rank = 0;
        if (!setError(api->GetDimensionsCount(info, &rank), "GetDimensionsCount")) {
            api->ReleaseTensorTypeAndShapeInfo(info);
            return false;
        }
        std::vector<int64_t> shape(rank, 0);
        if (rank && !setError(api->GetDimensions(info, shape.data(), rank), "GetDimensions")) {
            api->ReleaseTensorTypeAndShapeInfo(info);
            return false;
        }
        api->ReleaseTensorTypeAndShapeInfo(info);
        void* raw = nullptr;
        if (!setError(api->GetTensorMutableData(value, &raw), "GetTensorMutableData")) return false;
        const size_t count = static_cast<size_t>(product(shape));
        out.shape = std::move(shape);
        out.data.assign(static_cast<const float*>(raw), static_cast<const float*>(raw) + count);
        return true;
    }

    bool inputShape(OrtSession* session, size_t index, std::vector<int64_t>& shape) {
        OrtTypeInfo* typeInfo = nullptr;
        if (!setError(api->SessionGetInputTypeInfo(session, index, &typeInfo), "SessionGetInputTypeInfo")) return false;
        const OrtTensorTypeAndShapeInfo* tensorInfo = nullptr;
        if (!setError(api->CastTypeInfoToTensorInfo(typeInfo, &tensorInfo), "CastTypeInfoToTensorInfo")) {
            api->ReleaseTypeInfo(typeInfo);
            return false;
        }
        size_t rank = 0;
        if (!setError(api->GetDimensionsCount(tensorInfo, &rank), "GetDimensionsCount")) {
            api->ReleaseTypeInfo(typeInfo);
            return false;
        }
        shape.assign(rank, 0);
        if (rank && !setError(api->GetDimensions(tensorInfo, shape.data(), rank), "GetDimensions")) {
            api->ReleaseTypeInfo(typeInfo);
            return false;
        }
        api->ReleaseTypeInfo(typeInfo);
        return true;
    }

    bool createTensor(const std::vector<float>& values, const std::vector<int64_t>& shape, OrtValue** out) {
        void* data = const_cast<float*>(values.data());
        return setError(api->CreateTensorWithDataAsOrtValue(
                            memInfo, data, values.size() * sizeof(float),
                            shape.data(), shape.size(), ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, out),
                        "CreateTensorWithDataAsOrtValue");
    }

    bool createTensor(const std::vector<float>& values, const int64_t* shape, size_t rank, OrtValue** out) {
        void* data = const_cast<float*>(values.data());
        return setError(api->CreateTensorWithDataAsOrtValue(
                            memInfo, data, values.size() * sizeof(float),
                            shape, rank, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, out),
                        "CreateTensorWithDataAsOrtValue");
    }

    bool init(const std::string& dir) {
        modelDir = dir;
        const OrtApiBase* base = loadOrtApiBase(&ortLibrary, error);
        api = base ? base->GetApi(ORT_API_VERSION) : nullptr;
        if (!api) {
            if (error.empty()) error = "OrtGetApiBase/GetApi failed";
            return false;
        }

        std::ifstream hopFile(std::filesystem::path(dir) / "HOP");
        if (hopFile) {
            int parsed = 0;
            if (hopFile >> parsed && (parsed == 128 || parsed == 256)) hopSize = static_cast<size_t>(parsed);
        }

        if (!setError(api->CreateEnv(ORT_LOGGING_LEVEL_WARNING, "voxlock-engine", &ortEnv), "CreateEnv")) return false;
        if (!setError(api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &memInfo), "CreateCpuMemoryInfo")) return false;

        OrtSessionOptions* options = nullptr;
        if (!setError(api->CreateSessionOptions(&options), "CreateSessionOptions")) return false;
        if (!setError(api->SetIntraOpNumThreads(options, 1), "SetIntraOpNumThreads") ||
            !setError(api->SetInterOpNumThreads(options, 1), "SetInterOpNumThreads") ||
            !setError(api->SetSessionGraphOptimizationLevel(options, ORT_ENABLE_ALL), "SetSessionGraphOptimizationLevel")) {
            api->ReleaseSessionOptions(options);
            return false;
        }

        const std::filesystem::path enrollPath = std::filesystem::path(dir) / "enroll.onnx";
        const std::filesystem::path chunkPath = std::filesystem::path(dir) / "chunk_q8_mlp.onnx";
        const bool enrollOk = setError(api->CreateSession(ortEnv, enrollPath.c_str(), options, &enrollSession), "CreateSession(enroll)");
        const bool chunkOk = enrollOk && setError(api->CreateSession(ortEnv, chunkPath.c_str(), options, &chunkSession), "CreateSession(chunk)");
        api->ReleaseSessionOptions(options);
        if (!enrollOk || !chunkOk) return false;

        std::vector<int64_t> hShape;
        if (!inputShape(chunkSession, 4, hShape) || hShape.empty()) {
            if (error.empty()) error = "failed to inspect chunk h shape";
            return false;
        }
        h.shape = hShape;
        h.data.assign(static_cast<size_t>(product(hShape)), 0.0f);
        c = h;

        win2.resize(kNfft);
        for (size_t i = 0; i < kNfft; ++i) {
            const float w = 0.5f - 0.5f * static_cast<float>(std::cos(2.0 * 3.14159265358979323846 * static_cast<double>(i) / static_cast<double>(kNfft)));
            win2[i] = w * w;
        }
        const std::filesystem::path airPath = std::filesystem::path(dir) / "air_mask.onnx";
        if (std::filesystem::exists(airPath)) {
            std::string airErr;
            airReady = airRunner.load(api, ortEnv, memInfo, airPath, airErr);
            if (!airReady) airError = airErr;
        }
        if (!resamplerReady) buildResampler();
        resetResampler();
        resetSegment();
        loaded = true;
        return true;
    }

    bool runEnroll(const float* sample16k, size_t sampleCount) {
        if (!loaded) { setErrorText("engine not loaded"); return false; }
        if (sampleCount < kEnrollSamples) { setErrorText("enroll sample must be at least 3 s (48000 samples)"); return false; }
        std::vector<float> input(sample16k, sample16k + kEnrollSamples);
        const int64_t shape[2] = { 1, static_cast<int64_t>(kEnrollSamples) };
        OrtValue* inputValue = nullptr;
        if (!createTensor(input, shape, 2, &inputValue)) return false;
        const OrtValue* inputs[] = { inputValue };
        OrtValue* outputs[3] = { nullptr, nullptr, nullptr };
        const bool ok = setError(api->Run(enrollSession, nullptr, kEnrollInputNames, inputs, 1,
                                          kEnrollOutputNames, 3, outputs), "Run(enroll)");
        api->ReleaseValue(inputValue);
        if (!ok) {
            for (auto* value : outputs) if (value) api->ReleaseValue(value);
            return false;
        }
        TensorData out0, out1, out2;
        const bool copied = readShapeAndData(outputs[0], out0) &&
                            readShapeAndData(outputs[1], out1) &&
                            readShapeAndData(outputs[2], out2);
        for (auto* value : outputs) if (value) api->ReleaseValue(value);
        if (!copied) return false;
        enrollN = std::move(out0);
        k = std::move(out1);
        v = std::move(out2);
        resetStates();
        resetResampler();
        resetSegment();
        enrolled = true;
        return true;
    }

    bool runChunkStep(size_t frames, const float* wavData, size_t wavLength) {
        const int64_t wavShape[2] = { 1, static_cast<int64_t>(wavLength) };
        std::vector<float> wavCopy(wavData, wavData + wavLength);
        OrtValue* wavValue = nullptr;
        OrtValue* enrollValue = nullptr;
        OrtValue* kValue = nullptr;
        OrtValue* vValue = nullptr;
        OrtValue* hValue = nullptr;
        OrtValue* cValue = nullptr;
        auto cleanupInputs = [&]() {
            if (wavValue) api->ReleaseValue(wavValue);
            if (enrollValue) api->ReleaseValue(enrollValue);
            if (kValue) api->ReleaseValue(kValue);
            if (vValue) api->ReleaseValue(vValue);
            if (hValue) api->ReleaseValue(hValue);
            if (cValue) api->ReleaseValue(cValue);
        };
        bool ok = createTensor(wavCopy, wavShape, 2, &wavValue) &&
                  createTensor(enrollN.data, enrollN.shape, &enrollValue) &&
                  createTensor(k.data, k.shape, &kValue) &&
                  createTensor(v.data, v.shape, &vValue) &&
                  createTensor(h.data, h.shape, &hValue) &&
                  createTensor(c.data, c.shape, &cValue);
        if (!ok) { cleanupInputs(); return false; }
        const OrtValue* inputs[] = { wavValue, enrollValue, kValue, vValue, hValue, cValue };
        OrtValue* outputs[3] = { nullptr, nullptr, nullptr };
        ok = setError(api->Run(chunkSession, nullptr, kChunkInputNames, inputs, 6,
                               kChunkOutputNames, 3, outputs), "Run(chunk)");
        cleanupInputs();
        if (!ok) {
            for (auto* value : outputs) if (value) api->ReleaseValue(value);
            return false;
        }
        TensorData framesOut, hOut, cOut;
        bool copied = readShapeAndData(outputs[0], framesOut) &&
                      readShapeAndData(outputs[1], hOut) &&
                      readShapeAndData(outputs[2], cOut);
        for (auto* value : outputs) if (value) api->ReleaseValue(value);
        if (!copied) return false;
        if (framesOut.data.size() != frames * kNfft) {
            setErrorText("unexpected frames output size");
            return false;
        }
        if (hOut.data.size() != h.data.size() || cOut.data.size() != c.data.size()) {
            setErrorText("unexpected state output size");
            return false;
        }
        h = std::move(hOut);
        c = std::move(cOut);
        const size_t oldOla = ola.size();
        ola.resize(oldOla + frames * hopSize, 0.0f);
        env.resize(oldOla + frames * hopSize, 0.0f);
        for (size_t j = 0; j < frames; ++j) {
            const size_t offset = oldOla + j * hopSize;
            const float* frame = framesOut.data.data() + j * kNfft;
            for (size_t n = 0; n < kNfft; ++n) {
                ola[offset - oldOla + n] += frame[n];
                env[offset - oldOla + n] += win2[n];
            }
        }
        return true;
    }

    bool runFrames(size_t framesPerRun, std::vector<float>& out) {
        while (bufActive && buf.size() >= kNfft) {
            const size_t available = 1 + (buf.size() - kNfft) / hopSize;
            const size_t frames = (available < framesPerRun) ? available : framesPerRun;
            const size_t inputLength = (frames - 1) * hopSize + kNfft;
            if (!runChunkStep(frames, buf.data(), inputLength)) return false;
            const size_t done = frames * hopSize;
            const size_t outStart = out.size();
            out.resize(outStart + done);
            for (size_t i = 0; i < done; ++i) {
                const float e = env[i];
                out[outStart + i] = (e > kEnvEps ? ola[i] / e : 0.0f);
            }
            size_t cut = (dropped < done) ? dropped : done;
            dropped -= cut;
            out.erase(out.begin() + static_cast<std::ptrdiff_t>(outStart),
                      out.begin() + static_cast<std::ptrdiff_t>(outStart + cut));
            for (size_t i = outStart; i < out.size(); ++i) out[i] *= kGain;
            ola.erase(ola.begin(), ola.begin() + static_cast<std::ptrdiff_t>(done));
            env.erase(env.begin(), env.begin() + static_cast<std::ptrdiff_t>(done));
            buf.erase(buf.begin(), buf.begin() + static_cast<std::ptrdiff_t>(done));
        }
        return true;
    }

    bool push(const float* input, size_t count, std::vector<float>& out) {
        if (!enrolled) { setErrorText("not enrolled"); return false; }
        if (!input || count == 0) return true;
        nIn += count;
        if (!bufActive) {
            head.insert(head.end(), input, input + count);
            if (head.size() <= kPad) return true;
            buf.clear();
            buf.reserve(2 * kPad + head.size());
            for (size_t i = kPad; i >= 1; --i) buf.push_back(head[i]);
            buf.insert(buf.end(), head.begin(), head.end());
            dropped = kPad;
            bufActive = true;
        } else {
            buf.insert(buf.end(), input, input + count);
        }
        const size_t before = out.size();
        if (!runFrames(kFramesPerRun, out)) return false;
        nOut += out.size() - before;
        return true;
    }

    bool push48kImpl(const float* input, size_t count, std::vector<float>& out) {
        if (!enrolled) { setErrorText("not enrolled"); return false; }
        if (!input || count == 0) return true;
        in48Total += count;
        for (size_t i = 0; i < count; ++i) {
            splitSample(input[i], downPhase);
            if (in16Buf.size() >= kStep16k) {
                if (!process16Chunk(out)) return false;
            }
            downPhase += 1;
            if (downPhase == kDecimFactor) downPhase = 0;
        }
        return true;
    }

    bool flush48kImpl(std::vector<float>& out) {
        if (!enrolled) { setErrorText("not enrolled"); return false; }
        if (!in16Buf.empty() && !process16Chunk(out)) return false;
        std::vector<float> out16;
        if (!flush(out16)) return false;
        std::vector<float> raw48;
        upsampleSamplesRaw(out16, raw48);
        if (!emitRawLow(raw48, out)) return false;
        if (!flushAirQueues(out)) return false;
        while (out48Total < in48Total) {
            out.push_back(0.0f);
            out48Total += 1;
        }
        return true;
    }

    bool flush(std::vector<float>& out) {
        if (!enrolled) { setErrorText("not enrolled"); return false; }
        if (!bufActive) {
            resetSegment();
            return true;
        }
        std::vector<float> padded = buf;
        long start = static_cast<long>(buf.size()) - static_cast<long>(kPad) - 1;
        if (start < 0) start = 0;
        const long stop = static_cast<long>(buf.size()) - 1;
        for (long i = stop - 1; i >= start; --i) padded.push_back(buf[static_cast<size_t>(i)]);
        const long diff = static_cast<long>(padded.size()) - static_cast<long>(kNfft);
        long nfr = 0;
        if (hopSize == 128) {
            nfr = 1 + (diff >= 0 ? diff / static_cast<long>(hopSize) : -1);
        } else {
            const long ceilDiv = diff >= 0 ? (diff + static_cast<long>(hopSize) - 1) / static_cast<long>(hopSize) : -((-diff) / static_cast<long>(hopSize));
            nfr = 1 + ceilDiv;
        }
        if (nfr < 0) nfr = 0;
        const long target = (nfr > 0 ? (nfr - 1) * static_cast<long>(hopSize) + static_cast<long>(kNfft) : static_cast<long>(kNfft));
        if (target > static_cast<long>(padded.size())) {
            padded.resize(static_cast<size_t>(target), 0.0f);
        }
        buf = std::move(padded);
        bufActive = true;
        std::vector<float> ready;
        if (!runFrames(kFramesPerRun, ready)) return false;
        for (size_t i = 0; i < ola.size(); ++i) {
            const float e = env[i];
            ready.push_back((e > kEnvEps ? ola[i] / e : 0.0f) * kGain);
        }
        const size_t keep = (nIn > nOut) ? (nIn - nOut) : 0;
        const size_t take = keep < ready.size() ? keep : ready.size();
        out.insert(out.end(), ready.begin(), ready.begin() + static_cast<std::ptrdiff_t>(take));
        resetSegment();
        return true;
    }
};

VoxLockEngine::VoxLockEngine(const std::string& modelDir) : impl_(new Impl()) {
    impl_->init(modelDir);
}

VoxLockEngine::~VoxLockEngine() {
    if (!impl_) return;
    impl_->airRunner.release();
    if (impl_->api) {
        if (impl_->enrollSession) impl_->api->ReleaseSession(impl_->enrollSession);
        if (impl_->chunkSession) impl_->api->ReleaseSession(impl_->chunkSession);
        if (impl_->memInfo) impl_->api->ReleaseMemoryInfo(impl_->memInfo);
        if (impl_->ortEnv) impl_->api->ReleaseEnv(impl_->ortEnv);
    }
    unloadOrtApiBase(impl_->ortLibrary);
}

bool VoxLockEngine::ready() const { return impl_ && impl_->loaded && impl_->error.empty(); }
const std::string& VoxLockEngine::lastError() const { return impl_->error; }
bool VoxLockEngine::enroll(const float* sample16k, size_t sampleCount) { return impl_->runEnroll(sample16k, sampleCount); }
void VoxLockEngine::reset() { impl_->resetStates(); impl_->resetSegment(); if (impl_->airReady) impl_->airRunner.reset(); }
bool VoxLockEngine::airReady() const { return impl_ && impl_->airReady; }
const std::string& VoxLockEngine::airError() const { return impl_->airError; }
bool VoxLockEngine::push(const float* input16k, size_t inputCount, std::vector<float>& output) { return impl_->push(input16k, inputCount, output); }
bool VoxLockEngine::flush(std::vector<float>& output) { return impl_->flush(output); }
bool VoxLockEngine::push48k(const float* input48k, size_t inputCount, std::vector<float>& output48k) { return impl_->push48kImpl(input48k, inputCount, output48k); }
bool VoxLockEngine::flush48k(std::vector<float>& output48k) { return impl_->flush48kImpl(output48k); }
size_t VoxLockEngine::hop() const { return impl_->hopSize; }
size_t VoxLockEngine::stateFloats() const { return impl_->h.data.size(); }

} // namespace dfvst
