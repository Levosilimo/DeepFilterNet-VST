#include "VoxLockAir.h"
#include <onnxruntime_c_api.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <vector>

int main(int argc, char** argv) {
    if (argc < 4) {
        fprintf(stderr, "usage: voxlock_air_probe <air_mask.onnx> <steps|--steps N> <out.f32>\n");
        return 2;
    }
    int argi = 1;
    const char* modelPath = argv[argi++];
    int steps = 2;
    if (std::strcmp(argv[argi], "--steps") == 0 && argi + 1 < argc) {
        steps = std::atoi(argv[argi + 1]);
        argi += 2;
    } else {
        steps = std::atoi(argv[argi++]);
    }
    if (argi >= argc) {
        fprintf(stderr, "missing output path\n");
        return 2;
    }
    const char* outPath = argv[argi];

    const OrtApiBase* base = OrtGetApiBase();
    const OrtApi* api = base->GetApi(ORT_API_VERSION);
    OrtEnv* env = nullptr;
    OrtMemoryInfo* mem = nullptr;
    if (api->CreateEnv(ORT_LOGGING_LEVEL_WARNING, "airprobe", &env) != nullptr) return 3;
    if (api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &mem) != nullptr) return 3;
    dfvst::air::AirMaskRunner runner;
    std::string err;
    if (!runner.load(api, env, mem, modelPath, err)) {
        fprintf(stderr, "load: %s\n", err.c_str());
        return 1;
    }
    runner.reset();
    std::vector<float> mix(1536), tse(1536), high(1536), out(1536);
    std::vector<float> all;
    for (int s = 0; s < steps; ++s) {
        for (int i = 0; i < 1536; ++i) {
            const double t = static_cast<double>(s * 1536 + i) / 48000.0;
            const double lo = 0.25 * std::sin(2 * 3.14159265358979323846 * 1200.0 * t);
            const double hi = 0.15 * std::sin(2 * 3.14159265358979323846 * 10500.0 * t)
                            + 0.05 * std::sin(2 * 3.14159265358979323846 * 16000.0 * t);
            mix[i] = static_cast<float>(lo + hi);
            tse[i] = static_cast<float>(lo);
            high[i] = static_cast<float>(hi);
        }
        if (!runner.processStep(mix.data(), tse.data(), high.data(), out.data(), err)) {
            fprintf(stderr, "step: %s\n", err.c_str());
            return 2;
        }
        all.insert(all.end(), out.begin(), out.end());
    }
    std::ofstream f(outPath, std::ios::binary);
    f.write(reinterpret_cast<const char*>(all.data()), static_cast<std::streamsize>(all.size() * sizeof(float)));
    printf("ok %zu\n", all.size());
    runner.release();
    api->ReleaseMemoryInfo(mem);
    api->ReleaseEnv(env);
    return 0;
}
