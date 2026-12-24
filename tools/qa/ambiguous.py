#!/usr/bin/env python3
"""Octave-ambiguous targets for the Input Type test, declared before tuning the priors: for every profile,
notes inside its range whose wrong octave lies outside it. Writes raw float files, truth and list files for
the tracker harness.   ambiguous.py <out dir>"""
import sys, os, numpy as np, probes as P
out = sys.argv[1]; os.makedirs(out, exist_ok=True); fs = 48000
C = {'soprano': [('sub', m) for m in (57, 60, 62, 64)], 'altotenor': [('sub', m) for m in (46, 48, 51, 53)] + [('odd', m) for m in (66, 69, 72, 74)],
     'lowmale': [('odd', m) for m in (54, 56, 58, 60)] + [('sub', m) for m in (38, 41, 44)], 'bass': [('odd', m) for m in (47, 50, 52, 54)] + [('sub', m) for m in (30, 33, 35)],
     'easy': [('sub0', m) for m in (40, 45, 50, 55, 60, 65, 70, 76, 82)]}
rng = np.random.default_rng(3)
for name, L in C.items():
    f = open(f'{out}/{name}.txt', 'w')
    for kind, m in L:
        for q, v in enumerate('aeo'):
            x = []; tr = []
            for amt in ((.25, .4, .55, .7) if kind == 'sub' else (-14, -20, -26, -32) if kind == 'odd' else (0,) * 4):
                n = int(.7 * fs); t = np.arange(n) / fs; mm = m + .2 * np.sin(2 * np.pi * 5 * t) * np.clip(t / .3, 0, 1) + .1 * rng.normal()
                y = P.voice(mm, fs, v, rms_db=-18, **({'sub': amt} if kind == 'sub' else {'odd_db': amt} if kind == 'odd' else {})) + P.noise(rng, n, fs, 200, 8000, -48)
                g = np.zeros(int(.15 * fs)); x += [y, g]; tr += [P.hz(mm), g]
            b = f'{out}/{name}_{kind}{m}{v}'; np.concatenate(x).astype(np.float32).tofile(b + '.raw'); z = np.concatenate(tr)[::240]
            np.savetxt(b + '.csv', np.c_[np.arange(len(z)) * 240 / fs, z], '%.4f', ',', header='t,f'); f.write(f'{b}.raw {fs} {b}.csv {name}{m}{v}\n')
