import argparse
import json

import numpy as np
import onnxruntime as ort
import soundfile as sf

P_SIG = [-0.08397278, 1.22083953, 0.0052439]
P_BAK = [-0.13166888, 1.60915514, -0.39604546]
P_OVR = [-0.06766283, 1.11546468, 0.04602535]


def poly(v, coeffs):
    return float(np.poly1d(coeffs)(v))


def score(path, model_path):
    audio, sr = sf.read(path, dtype='float32', always_2d=True)
    audio = audio[:, 0]
    if sr != 16000:
        raise SystemExit(f'{path}: expected 16 kHz input, got {sr}')
    n = int(9.01 * sr)
    if len(audio) < n:
        k = int(np.ceil(n / len(audio)))
        audio = np.tile(audio, k)[:n]
    windows = max(1, int(np.floor(len(audio) / sr) - 9.01) + 1)
    sess = ort.InferenceSession(model_path, providers=['CPUExecutionProvider'])
    values = []
    for i in range(windows):
        seg = audio[i * sr:i * sr + n]
        if len(seg) < n:
            seg = np.pad(seg, (0, n - len(seg)))
        out = sess.run(None, {'input_1': seg[None, :].astype(np.float32)})[0][0]
        values.append(out.astype(float))
    raw = np.array(values).mean(0)
    mapped = [poly(raw[0], P_SIG), poly(raw[1], P_BAK), poly(raw[2], P_OVR)]
    return {
        'file': path,
        'windows': windows,
        'raw_sig_bak_ovr': [float(x) for x in raw],
        'SIG': mapped[0],
        'BAK': mapped[1],
        'OVRL': mapped[2],
    }


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('model', help='sig_bak_ovr.onnx (DNSMOS primary model)')
    parser.add_argument('wavs', nargs='+', help='16 kHz mono WAV files')
    args = parser.parse_args()
    rows = [score(p, args.model) for p in args.wavs]
    print(json.dumps(rows, indent=2))


if __name__ == '__main__':
    main()
