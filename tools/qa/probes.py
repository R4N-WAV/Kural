#!/usr/bin/env python3
"""Synthetic probes for Kural, rebuilt from the event tables of the reference capture (probe name, label,
start, length, level). Vowel formants were fitted to the capture's third-octave levels, so the probes are
equivalents, not the original files: results against the capture's numbers are approximate.

    python3 probes.py <out dir> [--fs 48000] [names...]      writes <name>.wav (stereo float32) + truth/<name>.npz
"""
import argparse, os, re
import numpy as np
from scipy.io import wavfile
from scipy.signal import butter, sosfilt

FORMANTS = {   # Hz, Hz (bandwidth), source tilt: fitted to the reference capture
    'a': ([722, 1089, 2492, 3415, 4702], [100, 92, 132, 250, 200], .91),
    'e': ([533, 1847, 2441, 3506, 4550], [69, 116, 122, 134, 150], .96),
    'i': ([279, 2322, 3092, 3937, 5229], [63, 60, 80, 100, 150], 1.08),
    'o': ([576, 855, 2409, 3222, 4378], [60, 110, 123, 203, 200], 1.03),
    'u': ([311, 881, 2268, 3429, 4423], [50, 98, 118, 120, 200], 1.06),
}
LEAD, TAIL = 2.0, 1.2


def tract(f, F, B):
    s = 2j * np.pi * f
    o = np.ones_like(f, complex)
    for a, b in zip(F, B):
        w, g = 2 * np.pi * a, np.pi * b
        o = o * (w * w + g * g) / ((s + g) ** 2 + w * w)
    return o


def hz(m): return 440.0 * 2 ** ((np.asarray(m, float) - 69) / 12)


def ramp(n, fs, ms=8.0):
    k = min(int(ms * fs / 1000), n // 2)
    w = np.ones(n)
    r = .5 - .5 * np.cos(np.pi * (np.arange(k) + .5) / k)
    w[:k] = r; w[n - k:] = r[::-1]
    return w


def voice(midi, fs, vowel='a', rms_db=-16., morph=None, h1_db=0., ph0=0., amp=None, sub=0., odd_db=0.):
    """midi: pitch per sample; additive harmonics through the vowel's formants (exact pitch, no aliasing)."""
    f0 = hz(midi); n = len(f0)
    ph = ph0 + 2 * np.pi * np.cumsum(f0) / fs
    ctl = np.arange(0, n + 48, 48); fc = np.interp(ctl, np.arange(n), f0)
    y = np.zeros(n)
    top = min(12000., .45 * fs)
    hs = np.arange(1, int(top / f0.min()) + 1)
    if sub > 0: hs = np.concatenate([hs, np.arange(.5, 12, 1.)])
    for h in hs:
        fh = h * fc
        if morph is None:
            F, B, t = FORMANTS[vowel]; a = tract(fh, F, B)
        else:
            t = 1.; a = np.zeros(len(fh), complex)
            pos = np.linspace(0, len(morph) - 1, len(fh)); i = np.minimum(pos.astype(int), len(morph) - 2); w = pos - i
            for k in range(len(morph) - 1):
                m = i == k
                if m.any():
                    F0, B0, _ = FORMANTS[morph[k]]; F1, B1, _ = FORMANTS[morph[k + 1]]
                    ww = w[m][:, None]
                    o = np.ones(m.sum(), complex); s = 2j * np.pi * fh[m]
                    for q in range(5):
                        wq = 2 * np.pi * (F0[q] + (F1[q] - F0[q]) * ww[:, 0]); g = np.pi * (B0[q] + (B1[q] - B0[q]) * ww[:, 0])
                        o *= (wq * wq + g * g) / ((s + g) ** 2 + wq * wq)
                    a[m] = o
        a = a * h ** -t * (fh < top)
        if h == 1: a = a * 10 ** (h1_db / 20)
        if h != int(h): a = a * sub
        elif h % 2 and odd_db: a = a * 10 ** (odd_db / 20)              # weak odd partials: the octave above looks real
        y += np.interp(np.arange(n), ctl, a.real) * np.sin(h * ph) + np.interp(np.arange(n), ctl, a.imag) * np.cos(h * ph)
    if amp is not None: y *= amp
    y *= ramp(n, fs)
    k = int(.02 * fs)
    r = np.sqrt(np.mean(y[k:-k] ** 2)) if n > 4 * k else np.sqrt(np.mean(y ** 2))
    return y * 10 ** (rms_db / 20) / r


def noise(rng, n, fs, lo, hi, rms_db):
    x = rng.standard_normal(n + 2048)
    x = sosfilt(butter(4, [lo, min(hi, .47 * fs)], 'band', fs=fs, output='sos'), x)[2048:] * ramp(n, fs, 6)
    return x * 10 ** (rms_db / 20) / np.sqrt(np.mean(x ** 2))


class Clip:
    def __init__(self, fs, dur):
        self.fs, self.n = fs, int(round((dur + TAIL) * fs)); self.x = np.zeros((self.n, 2)); self.midi = np.full(self.n, np.nan); self.ev = []
    def add(self, t0, y, label, midi=None, ch=(1, 1)):
        i = int(round(t0 * self.fs)); y = y[:self.n - i]
        self.x[i:i + len(y), 0] += y * ch[0]; self.x[i:i + len(y), 1] += y * ch[1]
        if midi is not None: self.midi[i:i + len(y)] = midi[:len(y)]
        self.ev.append((t0, len(y) / self.fs, label))


def T(d, fs): return np.arange(int(round(d * fs))) / fs


def seq(fs, items, gap=.1, start=LEAD):
    """items: (label, seconds, midi(t) or number, kwargs)"""
    c = Clip(fs, start + sum(d + gap for _, d, _, _ in items)); t0 = start
    for label, d, m, kw in items:
        t = T(d, fs); mm = m(t) if callable(m) else np.full(len(t), float(m))
        c.add(t0, voice(mm, fs, **kw), label, mm); t0 += d + gap
    return c


def phrase(fs, notes, seed, bpm_gap, fast=False):
    rng = np.random.default_rng(seed); t = LEAD; parts = []
    for k, (m, off, d) in enumerate(notes):
        if k % 3 == 0: parts.append(('s', t, .09, None)); t += .09
        elif k % 3 == 1: parts.append(('t', t, .095, None)); t += .095
        parts.append((f'note midi{m} off{off:+d}c', t, d, (m, off))); t += d + (bpm_gap if k % 4 == 3 else 0)
    c = Clip(fs, t); prev = None
    for label, t0, d, spec in parts:
        n = int(round(d * fs))
        if label == 's': c.add(t0, noise(rng, n, fs, 4500, 11000, -22.5), 's')
        elif label == 't':
            y = np.zeros(n); k = int(.055 * fs); b = noise(rng, n - k, fs, 2500, 8000, -20) * np.exp(-np.arange(n - k) / (.008 * fs)); y[k:] = b; c.add(t0, y, 't')
        else:
            m, off = spec; tt = T(d, fs); goal = m + off / 100
            sc = 0. if prev is None else np.clip(prev - goal, -2, 2) * .5
            walk = np.interp(tt, np.linspace(0, d, 6), rng.normal(0, .05, 6))
            v = (.12 + .1 * rng.random()) * np.clip((tt - .22) / .2, 0, 1) * np.sin(2 * np.pi * (5.2 + rng.random()) * tt)
            mm = goal + sc * np.exp(-tt / .022) + walk + v
            c.add(t0, voice(mm, fs, 'aeiou'[rng.integers(5)], rms_db=-19 + 2 * rng.normal()), label, mm); prev = goal
    return c


def build(name, fs):
    rng = np.random.default_rng(1234)
    if name == 'glide': return seq(fs, [('G#3->C4', 12., lambda t: 56 + t / 3, dict(rms_db=-14.4))])
    if name == 'glidedn': return seq(fs, [('C4->G#3', 12., lambda t: 60 - t / 3, dict(rms_db=-14.4))])
    m = re.fullmatch(r'glide(dn)?(\d+)', name)
    if m:                                                     # other speeds, cents/s
        v = int(m[2]) / 100; s = -1 if m[1] else 1; d = min(4 / v, 14.)
        return seq(fs, [(name, d, lambda t: (56 if s > 0 else 60) + s * v * t, dict(rms_db=-14.4))])
    if name == 'sines':
        c = Clip(fs, 10.); 
        for i, n in enumerate((45, 57, 69, 81)):
            t = T(1.8, fs); mm = np.full(len(t), n + .3); c.add(2. + 2 * i, .5012 * .99 * np.sin(2 * np.pi * hz(n + .3) * t) * ramp(len(t), fs, 10), f'sine midi{n}+30c', mm)
        return c
    m = re.fullmatch(r'sine(\d+)_([mp])(\d+)(?:_(-?\d+)dB)?', name)
    if m:                                                     # sine69_m30: A4 sung 30 c flat
        n = int(m[1]) + (1 if m[2] == 'p' else -1) * int(m[3]) / 100; t = T(3., fs); c = Clip(fs, 5.)
        c.add(2., 10 ** (int(m[4] or -6) / 20) * np.sin(2 * np.pi * hz(n) * t) * ramp(len(t), fs, 10), name, np.full(len(t), n)); return c
    if name == 'vowels': return seq(fs, [(f'{v} midi{m}+30c', .7, m + .3, dict(vowel=v)) for m in (48, 57, 67) for v in 'aeiou'])
    if name == 'detune': return seq(fs, [(f'A3{c:+d}c', .8, 57 + c / 100, dict(rms_db=-13.8)) for c in range(-50, 51, 10)], .2)
    if name == 'step':
        def st(j): return lambda t: 57.25 + j * np.clip((t - .45) / .008, 0, 1)
        return seq(fs, [(f'step{j:+d}', 1., st(j), dict(rms_db=-17.)) for j in (1, 2, 3, 5, 7, 12, -1, -2, -3, -5, -7, -12)], .12)
    if name == 'rev': return seq(fs, [(f'rev{c}', 1.6, lambda t, c=c: 57 + np.where(t < .8, c, -c) / 100, dict(rms_db=-15.)) for c in (20, 30, 40)], .2)
    if name == 'vib': return seq(fs, [(f'5.5Hz +-{d}c', 2., lambda t, d=d: 57.2 + d / 100 * np.sin(2 * np.pi * 5.5 * t), dict(rms_db=-14.9)) for d in (15, 30, 60, 100, 150)], .2)
    if name == 'vibrate': return seq(fs, [(f'{r}Hz +-50c', 1.8, lambda t, r=r: 57 + .5 * np.sin(2 * np.pi * r * t), dict(rms_db=-13.6)) for r in (2, 2.5, 3, 3.5, 4, 5, 6.5, 8)], .2)
    if name == 'boundary': return seq(fs, [(f'hover +-{d}c', 2.5, lambda t, d=d: 57.5 + d / 100 * np.sin(2 * np.pi * 1.3 * t), dict(rms_db=-12.6)) for d in (3, 8, 15, 25)], .2)
    if name == 'register': return seq(fs, [(f'midi{m}+30c', .9, m + .3, {}) for m in range(40, 88, 4)], .12)
    if name == 'weakf0': return seq(fs, [(f'H1 {d}dB', 1.2, 50.3, dict(vowel='i', h1_db=d, rms_db=-11.5)) for d in (0, -12, -24, -40, -60)], .15)
    if name == 'breath':
        c = Clip(fs, 12.2)
        for i, r in enumerate((0, .05, .1, .2, .4, .8, 1.6)):
            t = T(1.3, fs); mm = np.full(len(t), 57.3); y = voice(mm, fs, rms_db=-27)
            if r: y = y + noise(rng, len(t), fs, 200, 9000, -27 + 20 * np.log10(r))
            c.add(2 + 1.45 * i, y, f'noise/voice {r}', mm)
        return c
    if name == 'rough':
        it = []
        for j, s in ((0, 0), (10, 0), (25, 0), (50, 0), (0, .1), (0, .3), (0, .6), (20, .4)):
            jit = np.interp(np.arange(int(1.1 * fs)), np.arange(0, int(1.1 * fs) + 400, 400), rng.normal(0, 1, int(1.1 * fs) // 400 + 2)[:len(np.arange(0, int(1.1 * fs) + 400, 400))])
            it.append((f'jit{j}c sub{s}', 1.1, lambda t, j=j, q=jit: 50.3 + j / 100 * q[:len(t)], dict(sub=s, rms_db=-17.7)))
        return seq(fs, it, .15)
    if name == 'scoop': return seq(fs, [(f'scoop {c}c {d}s', 1., lambda t, c=c, d=d: 57 + c / 100 * np.exp(-3 * t / d), dict(rms_db=-15.9)) for c in (-100, -200, -400, 150) for d in (.06, .15, .3)])
    if name == 'trill': return seq(fs, [(f'trill {r}Hz', 2., lambda t, r=r: 58.2 + np.sign(np.sin(2 * np.pi * r * t)), dict(rms_db=-14.2)) for r in (3, 5, 8, 12)], .2)
    if name == 'octglide':
        it = []
        for d in (.1, .25, .5, 1., 2.):
            for s in (1, -1): it.append((f'oct{s:+d} {d}s', d + .6, lambda t, d=d, s=s: (50 if s > 0 else 62) + s * 12 * np.clip((t - .3) / d, 0, 1), dict(rms_db=-16.5)))
        return seq(fs, it, .15)
    if name == 'morph': return seq(fs, [('aeiou', 10., 57., dict(morph='aeiou', rms_db=-17.7))])
    if name == 'longhold': return seq(fs, [('drift', 14., lambda t: 57 + .12 * np.sin(2 * np.pi * .31 * t) + .1 * np.sin(2 * np.pi * .13 * t + 1), dict(rms_db=-14.))])
    if name == 'level': return seq(fs, [(f'{d}dB', .9, 57.3, dict(rms_db=-12.9 + d)) for d in range(0, -60, -6)], .15)
    if name == 'intune': return seq(fs, [(f'exact midi{m}', 1.4, float(m), dict(rms_db=-15.2)) for m in (45, 52, 57, 60, 64, 69)], .15)
    if name == 'shortn': return seq(fs, [(f'{d}s', max(d, .05), 57.35, dict(rms_db=-15.)) for d in (.02, .04, .06, .08, .12, .16, .24) for _ in range(3)], .2)
    if name == 'conson':
        c = Clip(fs, 11.5); t0 = 2.
        for k, m in enumerate((57.25, 59.25, 60.25, 62.25, 57.25, 59.25, 60.25, 62.25)):
            c.add(t0, noise(rng, int(.14 * fs), fs, *((2000, 7000) if k % 2 == 0 else (5000, 12000)), -22.), 'sh' if k % 2 == 0 else 'sibilant'); t0 += .14
            c.add(t0, voice(np.full(int(.45 * fs), m), fs, rms_db=-17), 'vowel', np.full(int(.45 * fs), m)); t0 += .45
            n = int(.095 * fs); y = np.zeros(n); q = int(.055 * fs); y[q:] = noise(rng, n - q, fs, 1500, 8000, -20) * np.exp(-np.arange(n - q) / (.008 * fs)); c.add(t0, y, 'plosive'); t0 += .095
            c.add(t0, voice(np.full(int(.35 * fs), m), fs, rms_db=-17), 'vowel2', np.full(int(.35 * fs), m)); t0 += .5
        return c
    M = [48, 50, 52, 53, 52, 50, 48, 45, 48, 52, 55, 53, 50, 48]; off = [2, -15, -34, 35, -15, 9, 21, 2, 12, -22, 17, -8, 28, -5]
    D = [.35, .35, .5, .25, .25, .8, .3, .3, .3, .4, .6, .25, .25, .8]
    if name == 'phraseM': return phrase(fs, list(zip(M, off, D)), 7, .08)
    if name == 'phraseF': return phrase(fs, list(zip([m + 12 for m in M], [6, -35, -18, 23, 35, 21, 2, -29, 9, -12, 18, 30, -20, 4], D)), 8, .08)
    if name == 'holdM': return phrase(fs, list(zip([45, 45, 48, 50, 52, 53, 52, 50, 48, 50, 45], [-5, -2, 29, 15, 5, 27, -33, -22, 11, -16, 8], [.25, .25, .3, .5, .9, .22, .22, .22, .4, .3, .7])), 21, .18)
    if name == 'holdF': return phrase(fs, list(zip([62, 62, 65, 67, 69, 70, 69, 67, 65, 67, 62], [-3, -6, 17, 11, 16, 32, -12, 13, -25, 20, -8], [.25, .25, .3, .5, .9, .22, .22, .22, .4, .3, .7])), 22, .18)
    if name == 'rapfast':
        r = np.random.default_rng(5); k = 40
        return phrase(fs, list(zip(r.choice([48, 50, 52, 53, 55], k).tolist(), r.integers(-36, 37, k).tolist(), (.09 + .07 * r.random(k)).tolist())), 9, .06, True)
    if name == 'bass': return seq(fs, [(f'{f}Hz', 1.6, 69 + 12 * np.log2(f / 440) , dict(vowel='o', rms_db=-15.)) for f in (31, 32.7, 41.2, 55, 60, 64.9, 65, 70, 82.4)], .25)
    if name == 'bassoff': return seq(fs, [(f'{f}Hz', 1.6, np.round(69 + 12 * np.log2(f / 440)) + .25, dict(vowel='o', rms_db=-15.)) for f in (31, 32.7, 41.2, 55, 60, 64.9, 65, 70, 82.4)], .25)
    if name.startswith('st_'):                                 # stereo routing
        c = Clip(fs, 8.); t = T(6., fs); mm = 57.3 + .2 * np.sin(2 * np.pi * .4 * t); y = voice(mm, fs, rms_db=-15)
        ch = dict(st_mono=(1, 1), st_Lonly=(1, 0), st_Ronly=(0, 1), st_invR=(1, -1))
        if name in ch: c.add(2., y, name, mm, ch[name]); return c
        z = voice(mm, fs, 'e', rms_db=-15); d = int(.0006 * fs)
        if name == 'st_diff': c.add(2., y, 'a L', mm, (1, 0)); c.add(2., z, 'e R', mm, (0, 1)); return c
        if name == 'st_delay': c.add(2., y, 'L', mm, (1, 0)); c.add(2. + d / fs, y, 'R delayed', mm, (0, 1)); return c
        if name == 'st_quad':
            from scipy.signal import hilbert
            c.add(2., y, 'L', mm, (1, 0)); c.add(2., np.imag(hilbert(y)), 'R 90deg', mm, (0, 1)); return c
        if name == 'st_flip':                                   # the voice moves L -> R -> anti-phase, 2 s each
            k = len(y) // 3; w = np.zeros((len(y), 2)); w[:k, 0] = 1; w[k:2 * k, 1] = 1; w[2 * k:] = (1, -1)
            for j in range(2): w[:, j] = np.convolve(np.pad(w[:, j], 480, 'edge'), np.ones(960) / 960, 'same')[480:-480]
            i = int(2 * fs); c.x[i:i + len(y)] += y[:, None] * w; c.midi[i:i + len(y)] = mm; c.ev.append((2., 6., name)); return c
    raise SystemExit('unknown probe ' + name)


ALL = 'glide glidedn sines vowels detune step rev vib vibrate boundary register weakf0 breath rough scoop trill octglide morph longhold level intune shortn conson phraseM phraseF rapfast bass bassoff st_mono st_Lonly st_Ronly st_invR st_diff st_delay st_quad st_flip'.split()
HOLD = ['holdM', 'holdF']


def make(a):
    out, fs, name = a
    c = build(name, fs)
    s = '' if fs == 48000 else f'_{fs}'
    wavfile.write(f'{out}/{name}{s}.wav', fs, c.x.astype(np.float32))
    np.savez_compressed(f'{out}/truth/{name}{s}.npz', midi=c.midi[::max(1, round(.005 * fs))].astype(np.float32), ev=np.array([(e[0], e[1]) for e in c.ev]), lab=np.array([e[2] for e in c.ev]))
    return name


if __name__ == '__main__':
    p = argparse.ArgumentParser(); p.add_argument('out'); p.add_argument('names', nargs='*'); p.add_argument('--fs', type=int, default=48000)
    a = p.parse_args(); os.makedirs(a.out + '/truth', exist_ok=True)
    from multiprocessing import Pool
    names = a.names or ALL + HOLD
    with Pool(4) as pool:
        for n in pool.imap_unordered(make, [(a.out, a.fs, n) for n in names]): print(n, end=' ', flush=True)
    print()
