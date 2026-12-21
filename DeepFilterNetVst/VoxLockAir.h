#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <onnxruntime_c_api.h>

namespace dfvst {
namespace air {

constexpr size_t kFs = 48000;
constexpr size_t kNfft = 1536;
constexpr size_t kHop = 768;
constexpr size_t kNBins = kNfft / 2 + 1;
constexpr double kCutoffHz = 7350.0;
constexpr size_t kNLow = 24;
constexpr size_t kNHigh = 24;
constexpr size_t kFeatDim = kNLow * 3 + kNHigh;
constexpr size_t kHiddenDim = 128;
constexpr size_t kNumLayers = 2;
constexpr size_t kStateLen = kNumLayers * kHiddenDim;
constexpr size_t kFramesPerStep = 2;
constexpr size_t kStep48k = kHop * kFramesPerStep;
constexpr size_t kHistLen = kHop + kStep48k;
constexpr float kPi = 3.14159265358979323846f;

class Fft1536 {
public:
    Fft1536() {
        for (size_t i = 0; i < kNfft; ++i) {
            const double angle = -2.0 * 3.14159265358979323846 * static_cast<double>(i) / static_cast<double>(kNfft);
            twiddle_[i] = std::complex<float>(static_cast<float>(std::cos(angle)), static_cast<float>(std::sin(angle)));
        }
        for (size_t i = 0; i < 512; ++i) {
            const double angle = -2.0 * 3.14159265358979323846 * static_cast<double>(i) / 512.0;
            tw512_[i] = std::complex<float>(static_cast<float>(std::cos(angle)), static_cast<float>(std::sin(angle)));
        }
        for (size_t i = 0; i < 512; ++i) {
            size_t r = 0;
            for (size_t b = 0; b < 9; ++b) r = (r << 1) | ((i >> b) & 1);
            bitrev_[i] = r;
        }
    }

    void transform(std::array<std::complex<float>, kNfft>& a, bool inverse) const {
        std::array<std::complex<float>, 512> sub[3];
        for (size_t r = 0; r < 3; ++r) {
            for (size_t n = 0; n < 512; ++n) sub[r][n] = a[3 * n + r];
            fft512(sub[r], inverse);
        }
        std::array<std::complex<float>, kNfft> out {};
        for (size_t k = 0; k < kNfft; ++k) {
            const size_t j = k % 512;
            std::complex<float> tw1 = twiddle_[k];
            if (inverse) tw1 = std::conj(tw1);
            const std::complex<float> tw2 = tw1 * tw1;
            out[k] = sub[0][j] + tw1 * sub[1][j] + tw2 * sub[2][j];
        }
        a = out;
    }

private:
    void fft512(std::array<std::complex<float>, 512>& a, bool inverse) const {
        for (size_t i = 0; i < 512; ++i) {
            const size_t j = bitrev_[i];
            if (i < j) std::swap(a[i], a[j]);
        }
        for (size_t len = 2; len <= 512; len <<= 1) {
            const size_t half = len / 2;
            const size_t step = 512 / len;
            for (size_t i = 0; i < 512; i += len) {
                for (size_t j = 0; j < half; ++j) {
                    std::complex<float> w = tw512_[j * step];
                    if (inverse) w = std::conj(w);
                    const std::complex<float> u = a[i + j];
                    const std::complex<float> v = a[i + j + half] * w;
                    a[i + j] = u + v;
                    a[i + j + half] = u - v;
                }
            }
        }
    }

    std::array<std::complex<float>, kNfft> twiddle_ {};
    std::array<std::complex<float>, 512> tw512_ {};
    std::array<size_t, 512> bitrev_ {};
};

struct ErbFilterbank48k {
    using BandMatrix = std::array<std::array<float, kNBins>, kNLow>;
    using Ranges = std::array<std::pair<size_t, size_t>, kNLow>;

    BandMatrix wLow {};
    BandMatrix wHighAna {};
    BandMatrix wHighSynth {};
    Ranges wLowRanges {};
    Ranges wHighAnaRanges {};
    Ranges wHighSynthRanges {};
    size_t airBinStart = kNBins;
    std::array<float, kNfft> window {};
    std::array<float, kNfft> win2 {};

    ErbFilterbank48k() {
        std::array<double, kNBins> freqs {};
        const double step = (static_cast<double>(kFs) * 0.5) / static_cast<double>(kNBins - 1);
        for (size_t k = 0; k < kNBins; ++k) freqs[k] = static_cast<double>(k) * step;

        buildBank(wLow, wLowRanges, freqs, 60.0, kCutoffHz, false);
        buildBank(wHighSynth, wHighSynthRanges, freqs, kCutoffHz, static_cast<double>(kFs) * 0.5, true);
        buildBank(wHighAna, wHighAnaRanges, freqs, kCutoffHz, static_cast<double>(kFs) * 0.5, false);

        airBinStart = kNBins;
        for (size_t k = 0; k < kNBins; ++k) {
            if (freqs[k] >= kCutoffHz) { airBinStart = k; break; }
        }
        const double denom = static_cast<double>(kNfft - 1);
        for (size_t n = 0; n < kNfft; ++n) {
            const double w = 0.5 - 0.5 * std::cos(2.0 * 3.14159265358979323846 * static_cast<double>(n) / denom);
            window[n] = static_cast<float>(w);
            win2[n] = static_cast<float>(w * w);
        }
    }

    static double hzToErb(double hz) { return 21.4 * std::log10(1.0 + 0.00437 * hz); }
    static double erbToHz(double erb) { return (std::pow(10.0, erb / 21.4) - 1.0) / 0.00437; }

    static void buildBank(BandMatrix& weights, Ranges& ranges, const std::array<double, kNBins>& freqs,
                          double fMin, double fMax, bool normalizePerBin) {
        const double erbMin = hzToErb(fMin);
        const double erbMax = hzToErb(fMax);
        std::array<double, kNLow + 2> edges {};
        for (size_t i = 0; i < edges.size(); ++i) {
            const double t = static_cast<double>(i) / static_cast<double>(kNLow + 1);
            edges[i] = erbToHz(erbMin + (erbMax - erbMin) * t);
        }
        for (auto& row : weights) row.fill(0.0f);
        for (size_t b = 0; b < kNLow; ++b) {
            const double lo = edges[b];
            const double center = edges[b + 1];
            const double hi = edges[b + 2];
            const double upDen = std::max(center - lo, 1e-6);
            const double dnDen = std::max(hi - center, 1e-6);
            for (size_t k = 0; k < kNBins; ++k) {
                const double f = freqs[k];
                const double up = (f - lo) / upDen;
                const double down = (hi - f) / dnDen;
                const double v = std::min(up, down);
                weights[b][k] = static_cast<float>(std::max(0.0, std::min(1.0, v)));
            }
        }
        if (normalizePerBin) {
            for (size_t k = 0; k < kNBins; ++k) {
                const double f = freqs[k];
                if (f < fMin) {
                    for (size_t b = 0; b < kNLow; ++b) weights[b][k] = 0.0f;
                    continue;
                }
                float colSum = 0.0f;
                for (size_t b = 0; b < kNLow; ++b) colSum += weights[b][k];
                if (colSum < 1e-8f) {
                    size_t bestB = 0;
                    double bestDist = 1e300;
                    for (size_t b = 0; b < kNLow; ++b) {
                        const double d = std::abs(edges[b + 1] - f);
                        if (d < bestDist) { bestDist = d; bestB = b; }
                    }
                    weights[bestB][k] = 1.0f;
                    colSum = 1.0f;
                }
                const float inv = 1.0f / std::max(colSum, 1e-8f);
                for (size_t b = 0; b < kNLow; ++b) weights[b][k] *= inv;
            }
        } else {
            for (size_t b = 0; b < kNLow; ++b) {
                float rowSum = 0.0f;
                for (float v : weights[b]) rowSum += v;
                if (rowSum < 1e-8f) {
                    size_t bestK = 0;
                    double bestDist = 1e300;
                    for (size_t k = 0; k < kNBins; ++k) {
                        const double d = std::abs(freqs[k] - edges[b + 1]);
                        if (d < bestDist) { bestDist = d; bestK = k; }
                    }
                    weights[b][bestK] = 1.0f;
                    rowSum = 1.0f;
                }
                const float inv = 1.0f / std::max(rowSum, 1e-8f);
                for (float& v : weights[b]) v *= inv;
            }
        }
        for (size_t b = 0; b < kNLow; ++b) {
            size_t start = kNBins;
            size_t end = 0;
            for (size_t k = 0; k < kNBins; ++k) {
                if (weights[b][k] > 0.0f) {
                    if (start == kNBins) start = k;
                    end = k + 1;
                }
            }
            ranges[b] = start >= end ? std::make_pair<size_t, size_t>(0, 0) : std::make_pair(start, end);
        }
    }

    void extractFeatures(const std::array<float, kNBins>& mixMag, const std::array<float, kNBins>& tseMag,
                         float* out) const {
        for (size_t b = 0; b < kNLow; ++b) {
            const auto [s, e] = wLowRanges[b];
            float mixLow = 0.0f;
            float tgtLow = 0.0f;
            for (size_t k = s; k < e; ++k) {
                mixLow += wLow[b][k] * mixMag[k];
                tgtLow += wLow[b][k] * tseMag[k];
            }
            float ratio = tgtLow / (mixLow + 1e-5f);
            ratio = std::max(0.0f, std::min(1.5f, ratio));
            out[b] = std::log1p(mixLow * 10.0f);
            out[kNLow + b] = std::log1p(tgtLow * 10.0f);
            out[kNLow * 2 + b] = ratio;
        }
        for (size_t b = 0; b < kNHigh; ++b) {
            const auto [s, e] = wHighAnaRanges[b];
            float mixHigh = 0.0f;
            for (size_t k = s; k < e; ++k) mixHigh += wHighAna[b][k] * mixMag[k];
            out[kNLow * 3 + b] = std::log1p(mixHigh * 10.0f);
        }
    }

    void projectMask(const std::array<float, kNHigh>& maskBands, std::array<float, kNBins>& outMask) const {
        const float transition = std::max(0.0f, std::min(1.0f, maskBands[0]));
        for (size_t k = 0; k < airBinStart; ++k) outMask[k] = transition;
        for (size_t k = airBinStart; k < kNBins; ++k) outMask[k] = 0.0f;
        for (size_t b = 0; b < kNHigh; ++b) {
            const float m = maskBands[b];
            const auto [s, e] = wHighSynthRanges[b];
            for (size_t k = s; k < e; ++k) outMask[k] += wHighSynth[b][k] * m;
        }
    }
};

class AirStftProcessor {
public:
    explicit AirStftProcessor(const ErbFilterbank48k& fb) : fb_(fb) { reset(); }

    void reset() {
        mixHist_.fill(0.0f);
        tseHist_.fill(0.0f);
        highHist_.fill(0.0f);
        olaBuf_.fill(0.0f);
        envBuf_.fill(0.0f);
        for (size_t i = 0; i < kHop; ++i) envBuf_[i] = fb_.win2[kHop + i];
    }

    void analyzeFrame(const float* mix, const float* tse, const float* high) {
        std::memmove(mixHist_.data(), mixHist_.data() + kStep48k, kHop * sizeof(float));
        std::memcpy(mixHist_.data() + kHop, mix, kStep48k * sizeof(float));
        std::memmove(tseHist_.data(), tseHist_.data() + kStep48k, kHop * sizeof(float));
        std::memcpy(tseHist_.data() + kHop, tse, kStep48k * sizeof(float));
        std::memmove(highHist_.data(), highHist_.data() + kStep48k, kHop * sizeof(float));
        std::memcpy(highHist_.data() + kHop, high, kStep48k * sizeof(float));
        for (size_t j = 0; j < kFramesPerStep; ++j) {
            const size_t off = j * kHop;
            for (size_t n = 0; n < kNfft; ++n) fftWork_[n] = { mixHist_[off + n] * fb_.window[n], 0.0f };
            fft_.transform(fftWork_, false);
            for (size_t k = 0; k < kNBins; ++k) mixMag_[k] = std::abs(fftWork_[k]);
            for (size_t n = 0; n < kNfft; ++n) fftWork_[n] = { tseHist_[off + n] * fb_.window[n], 0.0f };
            fft_.transform(fftWork_, false);
            for (size_t k = 0; k < kNBins; ++k) tseMag_[k] = std::abs(fftWork_[k]);
            auto* highSpec = &fftHigh_[j];
            for (size_t n = 0; n < kNfft; ++n) {
                (*highSpec)[n] = { highHist_[off + n] * fb_.window[n], 0.0f };
            }
            fft_.transform(*highSpec, false);
            fb_.extractFeatures(mixMag_, tseMag_, feats_.data() + j * kFeatDim);
        }
    }

    void synthesizeWithMasks(const std::array<std::array<float, kNBins>, kFramesPerStep>& masks, float* out) {
        const float invN = 1.0f / static_cast<float>(kNfft);
        for (size_t j = 0; j < kFramesPerStep; ++j) {
            auto& spec = fftHigh_[j];
            const auto& mask = masks[j];
            spec[0] = { spec[0].real() * mask[0], 0.0f };
            spec[kNfft / 2] = { spec[kNfft / 2].real() * mask[kNBins - 1], 0.0f };
            for (size_t k = 1; k < kNfft / 2; ++k) {
                const std::complex<float> c = spec[k] * mask[k];
                spec[k] = c;
                spec[kNfft - k] = std::conj(c);
            }
            fft_.transform(spec, true);
            const size_t off = j * kHop;
            for (size_t n = 0; n < kNfft; ++n) {
                olaBuf_[off + n] += spec[n].real() * invN * fb_.window[n];
                envBuf_[off + n] += fb_.win2[n];
            }
        }
        for (size_t n = 0; n < kStep48k; ++n) {
            const float denom = std::max(envBuf_[n], 1e-8f);
            out[n] = olaBuf_[n] / denom;
        }
        std::memmove(olaBuf_.data(), olaBuf_.data() + kStep48k, kHop * sizeof(float));
        for (size_t n = kHop; n < kHistLen; ++n) olaBuf_[n] = 0.0f;
        std::memmove(envBuf_.data(), envBuf_.data() + kStep48k, kHop * sizeof(float));
        for (size_t n = kHop; n < kHistLen; ++n) envBuf_[n] = 0.0f;
    }

    const std::array<float, kFramesPerStep * kFeatDim>& features() const { return feats_; }

private:
    const ErbFilterbank48k& fb_;
    Fft1536 fft_ {};
    std::array<float, kHistLen> mixHist_ {};
    std::array<float, kHistLen> tseHist_ {};
    std::array<float, kHistLen> highHist_ {};
    std::array<float, kHistLen> olaBuf_ {};
    std::array<float, kHistLen> envBuf_ {};
    std::array<std::complex<float>, kNfft> fftWork_ {};
    std::array<std::array<std::complex<float>, kNfft>, kFramesPerStep> fftHigh_ {};
    std::array<float, kNBins> mixMag_ {};
    std::array<float, kNBins> tseMag_ {};
    std::array<float, kFramesPerStep * kFeatDim> feats_ {};
};

class AirMaskRunner {
public:
    bool load(const OrtApi* api, OrtEnv* env, const OrtMemoryInfo* memInfo,
              const std::filesystem::path& modelPath, std::string& error) {
        api_ = api;
        memInfo_ = memInfo;
        fb_ = std::make_unique<ErbFilterbank48k>();
        stft_ = std::make_unique<AirStftProcessor>(*fb_);
        hState_.fill(0.0f);
        OrtSessionOptions* options = nullptr;
        if (!check(api_->CreateSessionOptions(&options), error, "CreateSessionOptions")) return false;
        if (!check(api_->SetIntraOpNumThreads(options, 1), error, "SetIntraOpNumThreads") ||
            !check(api_->SetInterOpNumThreads(options, 1), error, "SetInterOpNumThreads") ||
            !check(api_->SetSessionGraphOptimizationLevel(options, ORT_ENABLE_ALL), error, "SetSessionGraphOptimizationLevel")) {
            api_->ReleaseSessionOptions(options);
            return false;
        }
        const bool ok = check(api_->CreateSession(env, modelPath.c_str(), options, &session_), error, "CreateSession(air_mask)");
        api_->ReleaseSessionOptions(options);
        if (!ok) {
            session_ = nullptr;
            return false;
        }
        loaded_ = true;
        return true;
    }

    void release() {
        if (api_ && session_) {
            api_->ReleaseSession(session_);
            session_ = nullptr;
        }
        loaded_ = false;
    }

    void reset() {
        if (stft_) stft_->reset();
        hState_.fill(0.0f);
    }

    bool processStep(const float* mix, const float* tse, const float* high, float* outNeuralAir,
                     std::string& error) {
        if (!loaded_) { error = "air runner not loaded"; return false; }
        stft_->analyzeFrame(mix, tse, high);
        const int64_t featShape[3] = { 1, static_cast<int64_t>(kFramesPerStep), static_cast<int64_t>(kFeatDim) };
        const int64_t hShape[3] = { static_cast<int64_t>(kNumLayers), 1, static_cast<int64_t>(kHiddenDim) };
        auto& feats = const_cast<std::array<float, kFramesPerStep * kFeatDim>&>(stft_->features());
        OrtValue* featValue = nullptr;
        OrtValue* hValue = nullptr;
        if (!createTensor(feats.data(), feats.size(), featShape, 3, &featValue, error) ||
            !createTensor(hState_.data(), hState_.size(), hShape, 3, &hValue, error)) {
            if (featValue) api_->ReleaseValue(featValue);
            if (hValue) api_->ReleaseValue(hValue);
            return false;
        }
        const char* inputNames[] = { "feats", "h_in" };
        const char* outputNames[] = { "mask_bands", "h_out" };
        const OrtValue* inputs[] = { featValue, hValue };
        OrtValue* outputs[2] = { nullptr, nullptr };
        const bool ok = check(api_->Run(session_, nullptr, inputNames, inputs, 2, outputNames, 2, outputs),
                              error, "Run(air_mask)");
        if (featValue) api_->ReleaseValue(featValue);
        if (hValue) api_->ReleaseValue(hValue);
        if (!ok) {
            for (auto* value : outputs) if (value) api_->ReleaseValue(value);
            return false;
        }
        bool copied = false;
        void* maskRaw = nullptr;
        void* hRaw = nullptr;
        if (check(api_->GetTensorMutableData(outputs[0], &maskRaw), error, "GetTensorMutableData(mask_bands)") &&
            check(api_->GetTensorMutableData(outputs[1], &hRaw), error, "GetTensorMutableData(h_out)")) {
            const auto* maskBands = static_cast<const float*>(maskRaw);
            const auto* hOut = static_cast<const float*>(hRaw);
            for (size_t i = 0; i < kFramesPerStep; ++i) {
                std::array<float, kNHigh> bands {};
                for (size_t b = 0; b < kNHigh; ++b) bands[b] = maskBands[i * kNHigh + b];
                fb_->projectMask(bands, frameMasks_[i]);
            }
            std::memcpy(hState_.data(), hOut, kStateLen * sizeof(float));
            copied = true;
        }
        for (auto* value : outputs) if (value) api_->ReleaseValue(value);
        if (!copied) return false;
        stft_->synthesizeWithMasks(frameMasks_, outNeuralAir);
        return true;
    }

private:
    bool check(OrtStatus* status, std::string& error, const char* what) {
        if (!status) return true;
        if (api_) {
            const char* message = api_->GetErrorMessage(status);
            error = std::string(what) + ": " + (message ? message : "unknown");
            api_->ReleaseStatus(status);
        } else {
            error = std::string(what) + ": unknown";
        }
        return false;
    }

    bool createTensor(float* data, size_t count, const int64_t* shape, size_t rank, OrtValue** out, std::string& error) {
        return check(api_->CreateTensorWithDataAsOrtValue(
                         memInfo_, data, count * sizeof(float), shape, rank,
                         ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, out),
                     error, "CreateTensorWithDataAsOrtValue(air)");
    }

    const OrtApi* api_ = nullptr;
    const OrtMemoryInfo* memInfo_ = nullptr;
    OrtSession* session_ = nullptr;
    bool loaded_ = false;
    std::unique_ptr<ErbFilterbank48k> fb_;
    std::unique_ptr<AirStftProcessor> stft_;
    std::array<float, kStateLen> hState_ {};
    std::array<std::array<float, kNBins>, kFramesPerStep> frameMasks_ {};
};

} // namespace air
} // namespace dfvst
