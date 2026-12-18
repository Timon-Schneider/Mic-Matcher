"""
Objective check of a mic match.

    python tools/compare.py <processed.wav> <target.wav> [--plot out.png]

Compares the long-term voice spectrum of <processed.wav> (e.g. the source mic
rendered through Mic Matcher) with <target.wav> in auditory (ERB) bands and
prints the remaining difference. Rough guide: a broadband spectral difference
below ~0.5 dB per band is generally inaudible; 1-2 dB in a single band can be
heard on careful A/B with headphones.

Only needs numpy + scipy (matplotlib for --plot).
"""
import argparse
import sys
import warnings

import numpy as np
import scipy.io.wavfile as wavfile
from scipy.signal import get_window, resample_poly


def load(path):
    with warnings.catch_warnings():
        warnings.simplefilter("ignore")
        sr, x = wavfile.read(path)
    if x.dtype == np.int16:
        x = x / 2.0**15
    elif x.dtype == np.int32:
        x = x / 2.0**31
    elif x.dtype == np.uint8:
        x = (x - 128) / 128.0
    x = x.astype(np.float64)
    if x.ndim > 1:
        x = x.mean(axis=1)
    return sr, x


def frames_power(x, nfft, hop):
    w = get_window("hann", nfft, fftbins=True)
    n = 1 + (len(x) - nfft) // hop
    out = np.empty((n, nfft // 2 + 1))
    for i in range(0, n, 256):  # chunked to keep memory low
        j = min(n, i + 256)
        idx = np.arange(nfft)[None, :] + hop * np.arange(i, j)[:, None]
        out[i:j] = np.abs(np.fft.rfft(x[idx] * w, axis=1)) ** 2 / np.sum(w**2)
    return out


def active_mask(P, sr, nfft):
    f = np.arange(P.shape[1]) * sr / nfft
    e = 10 * np.log10(P[:, (f >= 80) & (f <= 12000)].sum(1) + 1e-30)
    thr = max(np.percentile(e, 95) - 35, np.percentile(e, 10) + 12)
    return e > thr


def erb(f):
    return 24.7 * (4.37 * f / 1000 + 1)


def erb_centres(lo, hi):
    e = lambda f: 21.4 * np.log10(1 + 0.00437 * f)
    ie = lambda E: (10 ** (E / 21.4) - 1) / 0.00437
    return ie(np.arange(e(lo), e(hi), 0.5))


def band_matrix(f, fc):
    B = np.zeros((len(f), len(fc)))
    for i, c in enumerate(fc):
        m = (f >= c - erb(c) / 2) & (f <= c + erb(c) / 2)
        if not m.any():
            m[np.argmin(np.abs(f - c))] = True
        B[m, i] = 1.0 / m.sum()
    return B


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("processed")
    ap.add_argument("target")
    ap.add_argument("--plot", help="write a PNG with the residual")
    a = ap.parse_args()

    sr, y = load(a.processed)
    srt, t = load(a.target)
    if srt != sr:
        t = resample_poly(t, sr, srt)
    n = min(len(y), len(t))
    y, t = y[:n], t[:n]

    nfft = 1 << int(round(np.log2(32768 * sr / 48000)))
    f = np.arange(nfft // 2 + 1) * sr / nfft
    fc = erb_centres(50, min(16000, 0.45 * sr))
    B = band_matrix(f, fc)
    Py, Pt = frames_power(y, nfft, nfft // 4), frames_power(t, nfft, nfft // 4)
    my, mt = active_mask(Py, sr, nfft), active_mask(Pt, sr, nfft)
    resid = 10 * np.log10((Pt[mt].mean(0) @ B) / (Py[my].mean(0) @ B))

    level = 10 * np.log10(np.mean(t**2) / np.mean(y**2))
    print("broadband level difference (target - processed): %+.2f dB" % level)
    for lo, hi in ((50, 100), (100, 1000), (1000, 5000), (5000, 12000), (12000, 16000)):
        m = (fc >= lo) & (fc < hi)
        if m.any():
            print("%6d - %5d Hz: rms %.2f dB, max %.2f dB" % (lo, hi, np.sqrt(np.mean(resid[m] ** 2)), np.abs(resid[m]).max()))
    m = (fc >= 100) & (fc <= 12000)
    print("overall 100 Hz - 12 kHz: rms %.2f dB, max %.2f dB" % (np.sqrt(np.mean(resid[m] ** 2)), np.abs(resid[m]).max()))

    if a.plot:
        import matplotlib

        matplotlib.use("Agg")
        import matplotlib.pyplot as plt

        plt.figure(figsize=(10, 4))
        plt.semilogx(fc, resid)
        plt.axhline(0, color="k", lw=0.8)
        plt.fill_between(fc, -0.5, 0.5, color="g", alpha=0.1, label="+-0.5 dB")
        plt.ylim(-6, 6)
        plt.grid(which="both", alpha=0.3)
        plt.xlabel("Hz")
        plt.ylabel("target - processed (dB)")
        plt.title("Remaining spectral difference (1 ERB bands, voice-active frames)")
        plt.legend()
        plt.tight_layout()
        plt.savefig(a.plot, dpi=100)
        print("plot written to", a.plot)


if __name__ == "__main__":
    sys.exit(main())
