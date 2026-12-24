#!/usr/bin/env python3
"""Transposed lead and fixed-interval harmony against 1.0: vowel distance from the dry vowel (the capture's
measure), distance from the same vocal tract resynthesised at the output pitch (truth, from the generator),
interval error on real vocals.   shift.py <base KuralRender> <new KuralRender> <probes> <vocals> <work> [lab]"""
import sys, os, json, glob, subprocess
import numpy as np
from multiprocessing import Pool
from scipy.io import wavfile
import qa, probes as P
B, N, PR, VO, W = sys.argv[1:6]; lab = ';lab=' + sys.argv[6] if len(sys.argv) > 6 else ''
SH = (-12, -7, -5, -3, -1, 1, 3, 5, 7, 12); IV = (-12, -5, 3, 4, 7, 12)
os.makedirs(W, exist_ok=True)
def lead(s): return f'scale=7;tuneOn=1;retune=20;leadPitch={s}'
def solo(i):
    o = int(np.sign(i)) if abs(i) == 12 else 0
    return f'scale=7;tuneOn=0;harmonyOn=1;dryLevel=-60;harmonyLevel=0;naturalness=0;v01_mode=1;v01_semis={0 if o else i};v01_octave={o};v01_pan=0;v01_level=0;v02_on=0;glide=0'
jobs = []
for e, b, x in (('b', B, ''), ('n', N, 'engine=2' + lab)):
    for s in SH: jobs.append((b, f'{PR}/vowels.wav|{W}/{e}_lead{s}.wav|256|{lead(s)}||{x}'))
    for i in IV:
        jobs.append((b, f'{PR}/vowels.wav|{W}/{e}_solo{i}.wav|256|{solo(i)}||{x}'))
        for v in sorted(glob.glob(VO + '/*.wav')): jobs.append((b, f'{v}|{W}/{e}_solo{i}_{os.path.basename(v)}|256|{solo(i)}||{x}'))
def go(k):
    for b in (B, N):
        f = f'{W}/j{k}_{b == N}.txt'; open(f, 'w').write('\n'.join(j for q, j in jobs[k::4] if q == b)); subprocess.run([b, 'jobs', f], stdout=subprocess.DEVNULL, check=False)
def dist(a, b, fs): q = qa.bands(a, fs) - qa.bands(b, fs); return np.sqrt(np.mean((q - q.mean()) ** 2))
def vow(a):
    e, kind, s = a; fs, y = wavfile.read(f'{W}/{e}_{kind}{s}.wav'); y = y[:, 0].astype(float); x = wavfile.read(PR + '/vowels.wav')[1][:, 0].astype(float); z = np.load(PR + '/truth/vowels.npz'); d, t, l = [], [], []
    for (t0, du), la in zip(z['ev'], z['lab']):
        i = int((t0 + du / 2 - .18) * fs); n = int(.36 * fs); v, m = str(la)[0], int(str(la).split('midi')[1][:2]); out = m + s + (.3 if kind == 'solo' else 0)
        ideal = P.voice(np.full(n + 9600, float(out)), fs, v)[4800:-4800]
        d.append(dist(y[i:i + n], x[i:i + n], fs)); t.append(dist(y[i:i + n], ideal, fs)); l.append(20 * np.log10(y[i:i + n].std() / x[i:i + n].std()))
    return e, kind, s, np.median(d), np.median(t), np.abs(l).max()
def iv(a):
    e, i, v = a; n = os.path.basename(v); fs, x = wavfile.read(v); y = wavfile.read(f'{W}/{e}_solo{i}_{n}')[1]; x = x[:, 0].astype(float); y = (y[:, 0] + y[:, 1]).astype(float)
    pi = qa.midi(qa.yin(x, fs)); po = qa.midi(qa.yin(y, fs, floor=40, win=.05) if i < 0 else qa.yin(y, fs)); lag = round(qa.env_lag(x, y, fs) / 5); k = len(pi); po = po[np.clip(np.arange(k) + lag, 0, len(po) - 1)]
    el = np.convolve(~np.isnan(pi), np.ones(13), 'same') >= 12.5; ok = el & ~np.isnan(po); er = np.abs(100 * (po - pi - i))[ok]
    return e, i, np.median(er), 100 * np.mean(er > 150), 100 * (1 - ok.sum() / el.sum())
if __name__ == '__main__':
    from multiprocessing.pool import ThreadPool
    ThreadPool(4).map(go, range(4))
    with Pool(4) as p:
        r = {q[:3]: q[3:] for q in p.map(vow, [(e, k, s) for e in 'bn' for k, S in (('lead', SH), ('solo', IV)) for s in S])}
        w = p.map(iv, [(e, i, v) for e in 'bn' for i in IV for v in sorted(glob.glob(VO + '/*.wav'))])
    print('vowels      shift |  1.0 vs dry  vs truth  level | 2.0 vs dry  vs truth  level')
    for k, S in (('lead', SH), ('solo', IV)):
        for s in S: b, n = r['b', k, s], r['n', k, s]; print(f'{k:8s} {s:+6d} st | {b[0]:9.2f} {b[1]:9.2f} {b[2]:6.2f} | {n[0]:9.2f} {n[1]:9.2f} {n[2]:6.2f}')
    print('solo harmony on real vocals: median |error| c / gross >150 c % / missing % (clip medians, then means)')
    for i in IV:
        o = []
        for e in 'bn': a = np.array([q[2:] for q in w if q[0] == e and q[1] == i]); o.append('%5.2f /%5.2f /%5.2f  (mean gross %.2f miss %.2f)' % (*np.median(a, 0), a[:, 1].mean(), a[:, 2].mean()))
        print(f'{i:+4d} st   1.0 {o[0]}   2.0 {o[1]}')
