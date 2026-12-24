#!/usr/bin/env python3
"""Blind listening sets: 1.0, 2.0, the dry take and a hidden repeat, level-matched (K-weighted, within 0.1 dB, on
the dry take's active parts), one common headroom trim per set, random letters. The key goes to a separate file.
blind.py <1.0 KuralRender> <2.0 KuralRender> <vocals dir> <out dir> [seed]"""
import sys, os, json, glob, random, subprocess, csv
import numpy as np, soundfile as sf
from scipy.io import wavfile
from scipy.signal import lfilter
B, N, V, O = sys.argv[1:5]; rng = random.Random(int(sys.argv[5]) if len(sys.argv) > 5 else 20261224); W = O + '/_work'; os.makedirs(W, exist_ok=True)
def kw(x):   # ITU-R BS.1770 weighting at 48 kHz
    x = lfilter([1.53512485958697, -2.69169618940638, 1.19839281085285], [1, -1.69065929318241, .73248077421585], x, axis=0)
    return lfilter([1, -2, 1], [1, -1.99004745483398, .99007225036621], x, axis=0)
STY = {'hard': 'retune=0;tuneVibrato=0', 'natural': 'retune=25;tuneVibrato=100', 'up5': 'retune=20;tuneVibrato=100;leadPitch=5'}
clips = sorted(glob.glob(V + '/v_*.wav')); rng.shuffle(clips); jobs = {B: [], N: []}; sets = []
for i, (sty, c) in enumerate([(s, clips[(3 * k + j) % len(clips)]) for k, s in enumerate(STY) for j in range(4)]):
    m = json.load(open(c[:-4] + '.json')); st = f"tuneOn=1;harmonyOn=0;key={m['key']};scale={m['scale']};{STY[sty]}"
    for e, b in (('1.0', B), ('2.0', N)): jobs[b].append(f'{c}|{W}/{i}_{e}.wav|256|{st}||' + ('engine=2' if b == N else ''))
    sets.append((sty, c, m))
for b, j in jobs.items(): open(W + '/j.txt', 'w').write('\n'.join(j)); subprocess.run([b, 'jobs', W + '/j.txt'], stdout=subprocess.DEVNULL, check=True)
order = list(range(len(sets))); rng.shuffle(order); key = [['set', 'letter', 'version', 'style', 'clip', 'gain_db']]; notes = [['set', 'style', 'letter', 'right notes 1-5', 'glitches or holes', 'sounds like the same singer 1-5', 'fatigue 1-5', 'rank (ties allowed)']]
for n, i in enumerate(order, 1):
    sty, c, m = sets[i]; dry = wavfile.read(c)[1][:, 0].astype(float); y = {'dry': dry, **{e: wavfile.read(f'{W}/{i}_{e}.wav')[1][:, 0].astype(float) for e in ('1.0', '2.0')}}
    e = np.convolve(kw(dry) ** 2, np.ones(4800) / 4800, 'same'); act = e > e.max() * 1e-3
    ref = np.mean(kw(dry)[act] ** 2); g = {k: np.sqrt(ref / np.mean(kw(v)[act] ** 2)) for k, v in y.items()}; y = {k: v * g[k] for k, v in y.items()}
    trim = min(1, 10 ** (-1.5 / 20) / max(np.abs(v).max() for v in y.values())); rep = rng.choice(['1.0', '2.0']); L = ['1.0', '2.0', rep + ' (repeat)']; rng.shuffle(L); d = f'{O}/set{n:02d}_{sty}'; os.makedirs(d, exist_ok=True)
    sf.write(d + '/dry.flac', y['dry'] * trim, 48000, subtype='PCM_24')
    for l, v in zip('ABC', L): k = v.split()[0]; sf.write(f'{d}/{l}.flac', y[k] * trim, 48000, subtype='PCM_24'); key.append([f'set{n:02d}', l, v, sty, m['id'], round(20 * np.log10(g[k]), 2)]); notes.append([f'set{n:02d}', sty, l, '', '', '', '', ''])
csv.writer(open(O + '/score_sheet.csv', 'w')).writerows(notes); csv.writer(open(O + '/../KEY_do_not_open.csv', 'w')).writerows(key)
import shutil; shutil.rmtree(W); print(len(order), 'sets')
