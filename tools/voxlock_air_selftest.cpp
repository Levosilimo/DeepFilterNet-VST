#include "VoxLockAir.h"
#include <complex>
#include <cstdio>
#include <cmath>
#include <vector>

int main() {
    using namespace dfvst::air;
    Fft1536 fft;
    std::array<std::complex<float>, kNfft> a{};
    std::array<std::complex<float>, kNfft> b{};
    double maxFft = 0.0;
    for (size_t i = 0; i < kNfft; ++i) {
        a[i] = { std::sin(0.01f * i) + 0.3f * std::cos(0.07f * i), std::sin(0.03f * i) };
        b[i] = a[i];
    }
    fft.transform(b, false);
    fft.transform(b, true);
    for (size_t i = 0; i < kNfft; ++i) {
        const double e = std::abs(b[i] - a[i] * static_cast<float>(kNfft));
        if (e > maxFft) maxFft = e;
    }

    ErbFilterbank48k fb;
    AirStftProcessor stft(fb);
    const int steps = 6;
    std::vector<float> inp(steps * kStep48k);
    std::vector<float> out(steps * kStep48k);
    for (size_t i = 0; i < inp.size(); ++i) {
        const double t = static_cast<double>(i) / 48000.0;
        inp[i] = static_cast<float>(0.3 * std::sin(2 * 3.14159265358979323846 * 8500.0 * t)
                                  + 0.25 * std::sin(2 * 3.14159265358979323846 * 14200.0 * t)
                                  + 0.15 * std::sin(2 * 3.14159265358979323846 * 440.0 * t));
    }
    inp[kStep48k + 512] += 0.5f;
    inp[kStep48k * 2 + 123] -= 0.4f;
    std::array<std::array<float, kNBins>, kFramesPerStep> unity{};
    for (auto& row : unity) row.fill(1.0f);
    for (int s = 0; s < steps; ++s) {
        stft.analyzeFrame(&inp[s * kStep48k], &inp[s * kStep48k], &inp[s * kStep48k]);
        stft.synthesizeWithMasks(unity, &out[s * kStep48k]);
    }
    double maxErr = 0.0;
    for (size_t i = kHop; i < out.size(); ++i) {
        const double e = std::fabs(out[i] - inp[i - kHop]);
        if (e > maxErr) maxErr = e;
    }
    printf("fft_inverse_max_err=%.3e stft_unity_max_err=%.3e out_peak=%.3f\n",
           maxFft, maxErr, std::fabs(out[steps * kStep48k - 100]));
    return (maxFft < 1e-2f && maxErr < 1e-4) ? 0 : 1;
}
