#!/usr/bin/env python3
"""Cuts 9 s real-vocal excerpts from the test-vocals branch into a development and a held-out set (no singer
is in both). Key and scale are the best fit of the reference pitch track to the major/minor templates.
    python3 vocals.py <test-vocals checkout> <out dir>      writes <out>/dev/*.wav|json and <out>/hold/*"""
import csv, json, os, sys, zlib
import numpy as np, soundfile as sf
from scipy.io import wavfile
from scipy.signal import resample_poly
src, out = sys.argv[1:3]
MAJ, MIN = (0, 2, 4, 5, 7, 9, 11), (0, 2, 3, 5, 7, 8, 10)
rows = [r for r in csv.DictReader(open(src + '/manifest.csv')) if r['f0_ref'] and float(r['seconds']) > 8]
by = {}
for r in rows: by.setdefault(r['dataset'] + ':' + r['singer'], []).append(r)
singers = sorted(by, key=lambda s: zlib.crc32(s.encode()))
songs = [s for s in singers if s.startswith('vocadito')]; other = [s for s in singers if not s.startswith('vocadito')]
sets = {'dev': songs[:9] + other[:3], 'hold': songs[9:21] + other[3:7]}
for name, ss in sets.items():
    os.makedirs(f'{out}/{name}', exist_ok=True)
    for s in ss:
        r = by[s][zlib.crc32(b'x' + s.encode()) % len(by[s])]
        x, fs = sf.read(f"{src}/audio/{r['id']}.flac", dtype='float64')
        f = np.genfromtxt(f"{src}/{r['f0_ref']}", delimiter=',', skip_header=1); t, f0 = f[:, 0], np.nan_to_num(f[:, 1])
        L = 9.; best = max(np.arange(0, max(.1, len(x) / fs - L), .5), key=lambda a: ((t >= a) & (t < a + L) & (f0 > 0)).sum())
        x = x[int(best * fs):int((best + L) * fs)]
        if fs != 48000: g = np.gcd(48000, fs); x = resample_poly(x, 48000 // g, fs // g)
        x = x * (10 ** (-3 / 20) / np.abs(x).max()); x = np.concatenate([np.zeros(24000), x, np.zeros(24000)])
        m = 69 + 12 * np.log2(f0[f0 > 0] / 440)
        def dev(root, sc): g = np.array([k for k in range(128) if (k - root) % 12 in sc]); return np.minimum(np.abs(m[:, None] - g).min(1), .5).mean()
        d, key, scale = min((dev(k, sc), k, i) for i, sc in enumerate((MAJ, MIN)) for k in range(12))
        pcs = sorted((key + p) % 12 for p in (MAJ, MIN)[scale]); b = f"{out}/{name}/v_{r['id']}"
        wavfile.write(b + '.wav', 48000, np.stack([x, x], 1).astype(np.float32))
        json.dump(dict(id=r['id'], singer=s, start=float(best), key=key, scale=scale, pcs=pcs, median_midi=float(np.median(m))), open(b + '.json', 'w'))
        print(name, r['id'], s, 'key', key, 'scale', scale, 'median', round(float(np.median(m)), 1))
