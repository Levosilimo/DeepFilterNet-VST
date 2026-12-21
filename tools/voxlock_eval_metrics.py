import argparse
import json

import numpy as np
import soundfile as sf


def band_filter(x, sr, hp=False, fc=7350.0):
    X = np.fft.rfft(x)
    f = np.fft.rfftfreq(len(x), 1.0 / sr)
    if hp:
        X[f < fc] = 0
    else:
        X[f >= fc] = 0
    return np.fft.irfft(X, len(x))


def metrics(x, sr, delay=0):
    x = x[delay:] if delay else x
    N = int(0.05 * sr)
    frames = []
    for i in range(0, len(x) - N + 1, N):
        seg = x[i:i + N]
        frames.append((float(np.sqrt(np.mean(seg * seg))), i))
    rs = np.array([r for r, i in frames])
    p10 = np.percentile(rs, 10)
    p50 = np.median(rs)
    p90 = np.percentile(rs, 90)
    thr = max(p10 * 4, p50 * 0.5)
    active = [(r, i) for r, i in frames if r > thr]
    X = np.fft.rfft(x)
    f = np.fft.rfftfreq(len(x), 1.0 / sr)
    e = np.abs(X) ** 2
    low = float(e[f < 7350].sum())
    high = float(e[f >= 7350].sum())
    if active:
        y = np.concatenate([x[i:i + N] for r, i in active])
        Y = np.fft.rfft(y)
        fy = np.fft.rfftfreq(len(y), 1.0 / sr)
        ey = np.abs(Y) ** 2
        alow = float(ey[fy < 7350].sum())
        ahigh = float(ey[fy >= 7350].sum())
        sp = float(np.median([r for r, i in active]))
    else:
        alow = ahigh = 0.0
        sp = 0.0
    floor = float(np.median([r for r, i in frames if r <= p10]))
    return {
        'duration_s': len(x) / sr,
        'rms': float(np.sqrt(np.mean(x * x))),
        'peak': float(np.abs(x).max()),
        'active_frac': len(active) / len(frames),
        'active_speech_rms': sp,
        'floor_rms': floor,
        'snr_db': float(20 * np.log10((sp + 1e-12) / (floor + 1e-12))),
        'high_share': high / (low + high + 1e-30),
        'active_high_share': ahigh / (alow + ahigh + 1e-30),
        'zero_frac': float((x == 0).mean()),
        'p10': float(p10), 'p50': float(p50), 'p90': float(p90),
    }


def read(path):
    x, sr = sf.read(path, dtype='float32', always_2d=True)
    return x[:, 0], sr


def compare(a, b):
    return {
        'cosine': float(np.dot(a, b) / (np.linalg.norm(a) * np.linalg.norm(b) + 1e-30)),
        'energy_ratio': float(np.dot(b, b) / (np.dot(a, a) + 1e-30)),
        'db': float(10 * np.log10((np.dot(b, b) + 1e-30) / (np.dot(a, a) + 1e-30))),
    }


def trim(x, delay, length):
    y = x[delay:delay + length]
    if len(y) < length:
        y = np.pad(y, (0, length - len(y)))
    return y[:length]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--raw', required=True)
    parser.add_argument('--noair', required=True)
    parser.add_argument('--air', required=True)
    parser.add_argument('--noair-delay', type=int, default=60)
    parser.add_argument('--air-delay', type=int, default=828)
    args = parser.parse_args()

    raw, sr = read(args.raw)
    noair, sr2 = read(args.noair)
    air, sr3 = read(args.air)
    if sr != 48000 or sr2 != 48000 or sr3 != 48000:
        raise SystemExit('all inputs must be 48 kHz')
    n = min(len(raw), len(noair), len(air))
    raw = raw[:n]
    noair = trim(noair, args.noair_delay, n)
    air = trim(air, args.air_delay, n)

    raw_low = band_filter(raw, sr, hp=False)
    raw_high = band_filter(raw, sr, hp=True)
    noair_low = band_filter(noair, sr, hp=False)
    noair_high = band_filter(noair, sr, hp=True)
    air_low = band_filter(air, sr, hp=False)
    air_high = band_filter(air, sr, hp=True)

    out = {
        'sr': sr,
        'samples': n,
        'raw': metrics(raw, sr),
        'noair': metrics(noair, sr),
        'air': metrics(air, sr),
        'low_air_vs_noair': compare(noair_low, air_low),
        'high_raw_vs_air': compare(raw_high, air_high),
        'high_raw_vs_noair': compare(raw_high, noair_high),
    }
    print(json.dumps(out, indent=2))


if __name__ == '__main__':
    main()
