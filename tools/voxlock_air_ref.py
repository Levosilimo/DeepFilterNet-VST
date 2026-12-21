import argparse
import sys

import numpy as np
import onnxruntime as ort

FS = 48000
NFFT = 1536
HOP = 768
NBINS = NFFT // 2 + 1
CUT = 7350.0
NLOW = 24
NHIGH = 24
FEAT = 96
HIST = HOP + NFFT


def hz2erb(hz):
    return 21.4 * np.log10(1.0 + 0.00437 * hz)


def erb2hz(e):
    return (10.0 ** (e / 21.4) - 1.0) / 0.00437


def build(nbands, fmin, fmax, freqs, norm_per_bin):
    erbmin = hz2erb(fmin)
    erbmax = hz2erb(fmax)
    edges = np.array([erb2hz(erbmin + (erbmax - erbmin) * i / (nbands + 1)) for i in range(nbands + 2)])
    w = np.zeros((nbands, NBINS), dtype=np.float32)
    for b in range(nbands):
        lo, center, hi = edges[b], edges[b + 1], edges[b + 2]
        up = (freqs - lo) / max(center - lo, 1e-6)
        dn = (hi - freqs) / max(hi - center, 1e-6)
        w[b] = np.clip(np.minimum(up, dn), 0.0, 1.0).astype(np.float32)
    if norm_per_bin:
        for k, f in enumerate(freqs):
            if f < fmin:
                w[:, k] = 0
                continue
            cs = w[:, k].sum()
            if cs < 1e-8:
                b = np.argmin(np.abs(edges[1:-1] - f))
                w[b, k] = 1
                cs = 1
            w[:, k] *= np.float32(1.0 / max(cs, 1e-8))
    else:
        for b in range(nbands):
            rs = w[b].sum()
            if rs < 1e-8:
                k = np.argmin(np.abs(freqs - edges[b + 1]))
                w[b, k] = 1
                rs = 1
            w[b] *= np.float32(1.0 / max(rs, 1e-8))
    ranges = []
    for b in range(nbands):
        nz = np.nonzero(w[b] > 0)[0]
        ranges.append((int(nz[0]), int(nz[-1]) + 1) if len(nz) else (0, 0))
    return w, ranges


freqs = np.arange(NBINS, dtype=np.float64) * (FS * 0.5) / (NBINS - 1)
w_low, r_low = build(NLOW, 60.0, CUT, freqs, False)
w_hs, r_hs = build(NHIGH, CUT, FS * 0.5, freqs, True)
w_ha, r_ha = build(NHIGH, CUT, FS * 0.5, freqs, False)
air_start = int(np.searchsorted(freqs, CUT))
window = (0.5 - 0.5 * np.cos(2 * np.pi * np.arange(NFFT) / (NFFT - 1))).astype(np.float32)
win2 = window * window


def extract(mixm, tsem):
    out = np.zeros(FEAT, dtype=np.float32)
    for b in range(NLOW):
        s, e = r_low[b]
        ml = 0.0
        tl = 0.0
        for k in range(s, e):
            ml += float(w_low[b, k]) * float(mixm[k])
            tl += float(w_low[b, k]) * float(tsem[k])
        ratio = max(0.0, min(1.5, tl / (ml + 1e-5)))
        out[b] = np.log1p(ml * 10.0)
        out[NLOW + b] = np.log1p(tl * 10.0)
        out[2 * NLOW + b] = ratio
    for b in range(NHIGH):
        s, e = r_ha[b]
        mh = 0.0
        for k in range(s, e):
            mh += float(w_ha[b, k]) * float(mixm[k])
        out[3 * NLOW + b] = np.log1p(mh * 10.0)
    return out


def project(bands, out):
    transition = max(0.0, min(1.0, float(bands[0])))
    out[:air_start] = transition
    out[air_start:] = 0
    for b in range(NHIGH):
        s, e = r_hs[b]
        m = bands[b]
        for k in range(s, e):
            out[k] += w_hs[b, k] * m
    return out


class Stft:
    def __init__(self):
        self.mix = np.zeros(HIST, dtype=np.float32)
        self.tse = np.zeros(HIST, dtype=np.float32)
        self.high = np.zeros(HIST, dtype=np.float32)
        self.ola = np.zeros(HIST, dtype=np.float32)
        self.env = np.zeros(HIST, dtype=np.float32)
        self.env[:HOP] = win2[HOP:]
        self.feats = np.zeros((2, FEAT), dtype=np.float32)
        self.hist = np.zeros((2, NFFT), dtype=np.complex64)

    def analyze(self, mix, tse, high):
        self.mix[:HOP] = self.mix[NFFT:NFFT + HOP].copy()
        self.mix[HOP:HIST] = mix
        self.tse[:HOP] = self.tse[NFFT:NFFT + HOP].copy()
        self.tse[HOP:HIST] = tse
        self.high[:HOP] = self.high[NFFT:NFFT + HOP].copy()
        self.high[HOP:HIST] = high
        for j in range(2):
            off = j * HOP
            m = np.fft.rfft(self.mix[off:off + NFFT] * window)
            t = np.fft.rfft(self.tse[off:off + NFFT] * window)
            self.hist[j] = np.fft.fft(self.high[off:off + NFFT] * window)
            self.feats[j] = extract(np.abs(m), np.abs(t))

    def synth(self, masks):
        out = np.zeros(NFFT, dtype=np.float32)
        for j in range(2):
            spec = self.hist[j].copy()
            mask = masks[j]
            spec[0] = complex(spec[0].real * mask[0], 0)
            spec[NFFT // 2] = complex(spec[NFFT // 2].real * mask[NBINS - 1], 0)
            for k in range(1, NFFT // 2):
                c = spec[k] * mask[k]
                spec[k] = c
                spec[NFFT - k] = np.conj(c)
            inv = np.fft.ifft(spec)
            off = j * HOP
            self.ola[off:off + NFFT] += inv.real * window
            self.env[off:off + NFFT] += win2
        for n in range(NFFT):
            out[n] = self.ola[n] / max(self.env[n], 1e-8)
        self.ola[:HOP] = self.ola[NFFT:NFFT + HOP].copy()
        self.ola[HOP:HIST] = 0
        self.env[:HOP] = self.env[NFFT:NFFT + HOP].copy()
        self.env[HOP:HIST] = 0
        return out


def run(model, steps=3):
    sess = ort.InferenceSession(model, providers=['CPUExecutionProvider'])
    st = Stft()
    h = np.zeros((2, 1, 128), dtype=np.float32)
    outs = []
    for s in range(steps):
        mix = np.zeros(1536, np.float32)
        tse = np.zeros(1536, np.float32)
        high = np.zeros(1536, np.float32)
        for i in range(1536):
            t = (s * 1536 + i) / 48000.0
            lo = 0.25 * np.sin(2 * np.pi * 1200.0 * t)
            hi = 0.15 * np.sin(2 * np.pi * 10500.0 * t) + 0.05 * np.sin(2 * np.pi * 16000.0 * t)
            mix[i] = lo + hi
            tse[i] = lo
            high[i] = hi
        st.analyze(mix, tse, high)
        res = sess.run(None, {'feats': st.feats[None, :, :], 'h_in': h})
        mb = res[0].reshape(2, NHIGH)
        h = res[1]
        masks = [np.zeros(NBINS, dtype=np.float32) for _ in range(2)]
        for j in range(2):
            project(mb[j], masks[j])
        outs.append(st.synth(masks))
    return np.concatenate(outs)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('model')
    parser.add_argument('--steps', type=int, default=3)
    parser.add_argument('--compare', help='raw float32 output from voxlock_air_probe')
    args = parser.parse_args()
    out = run(args.model, args.steps)
    print(f'py len={len(out)} rms={float(np.sqrt((out * out).mean())):.6f} peak={float(np.abs(out).max()):.6f}')
    if args.compare:
        cpp = np.fromfile(args.compare, dtype=np.float32)
        if len(cpp) != len(out):
            print(f'length mismatch py={len(out)} cpp={len(cpp)}')
            return 2
        maxdiff = float(np.abs(out - cpp).max())
        rel = float(np.linalg.norm(out - cpp) / (np.linalg.norm(out) + 1e-30))
        cos = float(np.dot(out, cpp) / (np.linalg.norm(out) * np.linalg.norm(cpp) + 1e-30))
        print(f'maxdiff={maxdiff:.6e} rel_l2={rel:.6e} cosine={cos:.7f}')
        if cos < 0.9999 or rel > 0.02:
            print('FAIL: C++ vs Python reference mismatch')
            return 1
        print('PASS')
    return 0


if __name__ == '__main__':
    sys.exit(main())
