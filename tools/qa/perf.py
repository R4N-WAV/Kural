#!/usr/bin/env python3
"""Paired real-time cost, 1.0 against 2.0 (tuning alone, hard): randomised order, same host code, per-callback
times; geometric mean of the paired ratios with a one-sided 95 % bootstrap bound.
perf.py <1.0 KuralRender> <2.0 KuralRender> <probes> [full]"""
import sys, subprocess, random, numpy as np
B, N, P = sys.argv[1:4]; full = len(sys.argv) > 4
S = 'tuneOn=1;retune=0;tuneVibrato=0;scale=7'
def one(b, w, blk, sec, s=S): return np.array(list(map(float, subprocess.run([b, 'bench', w, str(blk), str(sec), '1', s, 'engine=2'], capture_output=True, text=True).stdout.split())))
rng = random.Random(1); boot = np.random.default_rng(1)
C = [('48 kHz stereo', '-', b, 60 if b in (64, 512) else 20) for b in (32, 64, 128, 256, 512, 1024)]
if full: C += [(f'{r} kHz', f'{P}/phraseM_{f}.wav', b, 20) for r, f in (('44.1', 44100), ('96', 96000)) for b in (64, 256, 1024)]
C += [('48 k ambiguous', f'{P}/rough.wav', 64, 20), ('48 k breath', f'{P}/breath.wav', 64, 20)]
print('condition        block | 1.0: p50   p95  p99.9    max us  ns/smp | 2.0: p50   p95  p99.9    max us  ns/smp | ratio 2.0/1.0 (upper 95 %): mean p50 p95 p99.9')
for n, w, b, sec in C:
    o, k = [], []
    for i in range(10):
        q = [(B, o), (N, k)]; rng.shuffle(q)
        for x, l in q: l.append(one(x, w, b, sec))
    o, k = np.array(o), np.array(k); r = np.log(k / o); idx = boot.integers(0, 10, (10000, 10)); up = np.exp(np.quantile(r[idx].mean(1), .95, 0)); g = np.exp(r.mean(0))
    f = lambda a: '%7.1f %6.1f %6.1f %8.1f %7.1f' % tuple(np.median(a, 0)[:5])
    print(f'{n:15s} {b:5d} | {f(o)} | {f(k)} | ' + '  '.join(f'{g[j]:.2f} ({up[j]:.2f})' for j in (4, 0, 1, 2)), flush=True)
