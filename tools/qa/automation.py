#!/usr/bin/env python3
"""Automation, routing and headroom checks.   automation.py <1.0 KuralRender> <2.0 KuralRender> <probes> <vocals> <work>"""
import sys, os, subprocess, glob, numpy as np
from scipy.io import wavfile
from scipy.signal import resample_poly
import qa
B, N, P, V, W = sys.argv[1:]; os.makedirs(W, exist_ok=True)
H = 'scale=7;tuneOn=1;retune=0;tuneVibrato=0;harmonyOn=0'
E = 'engine=2'
def render(jobs):
    ps = []
    for b in (B, N):
        l = [j for q, j in jobs if q == b]
        for k in range(2): f = f'{W}/a{b == N}{k}.txt'; open(f, 'w').write('\n'.join(l[k::2])); ps.append(subprocess.Popen([b, 'jobs', f], stdout=subprocess.DEVNULL))
    [p.wait() for p in ps]
J = {'pitch 0,+5,-5': (H, '5.001:leadPitch=5;8.001:leadPitch=-5'), 'retune 400 to 0': (H.replace('retune=0', 'retune=400'), '6.001:retune=0'),
     'key/scale': (H, '4:scale=1;6:key=6;8:scale=0'), 'tune off/on': (H, '4:tuneOn=0;5:tuneOn=1;6:tuneOn=0;7:tuneOn=1'), 'bypass': (H + ';harmonyOn=1;reverbMix=30', '4:bypass=1;5:bypass=0;6:bypass=1;6.02:bypass=0'),
     'harmony toggles': (H, '4:harmonyOn=1;5:harmonyOn=0;5.03:harmonyOn=1;6:v03_on=1;7:v03_on=0'), 'formant': (H, '4:leadFormant=5;6:leadFormant=-5;8:leadFormant=0'), 'input type': (H, '4:inputType=1;5:inputType=5;6:inputType=2;7:inputType=0')}
jobs = []
for k, (s, e) in J.items():
    n = k.replace(' ', '_').replace('/', '-').replace(',', '_')
    if 'inputType' not in e: jobs.append((B, f'{P}/longhold.wav|{W}/b_{n}.wav|256|{s}|{e}|'))
    jobs.append((N, f'{P}/longhold.wav|{W}/n_{n}.wav|256|{s}|{e}|{E}'))
presets = subprocess.run([N, 'factory'], capture_output=True, text=True).stdout.splitlines()
names = list(dict.fromkeys(l.split(',')[0] for l in presets)); vals = {n: ';'.join(f"{l.split(',')[1]}={l.split(',')[2]}" for l in presets if l.startswith(n + ',') and ',bypass,' not in l) for n in names}
voc = sorted(glob.glob(V + '/*.wav'))[3]
for n in names:
    m = n.replace(' ', '_'); jobs.append((N, f'{voc}|{W}/np_{m}.wav|256|{vals[n]}||{E}')); jobs.append((B, f'{voc}|{W}/bp_{m}.wav|256|{";".join(x for x in vals[n].split(";") if not x.startswith("inputType"))}||'))
render(jobs)
x = wavfile.read(P + '/longhold.wav')[1][:, 0]; nat = np.abs(np.diff(x)).max()
print(f'largest sample step, as a multiple of the input\'s own ({nat:.4f}); pitch reached')
for k in J:
    n = k.replace(' ', '_').replace('/', '-').replace(',', '_'); o = []
    for e in 'bn':
        f = f'{W}/{e}_{n}.wav'
        if not os.path.exists(f): o.append('      -'); continue
        y = wavfile.read(f)[1][:, 0].astype(float); s = np.abs(np.diff(y)); t = int(np.argmax(s)); r = f'{s.max() / nat:5.2f} at {t / 48000:6.3f} s'
        if k.startswith('pitch'): p = qa.midi(qa.yin(y, 48000)); r += '  midi ' + '/'.join('%.2f' % np.nanmedian(p[int(a / .005):int((a + 1) / .005)]) for a in (3.5, 6, 9)) + '  reaches +5 in %d ms' % (5 * np.argmax(np.abs(p[1000:] - 62) < .1))
        o.append(r)
    print(f'  {k:18s} 1.0 {o[0]}   2.0 {o[1]}')
def tp(y): return 20 * np.log10(max(np.abs(resample_poly(y[:, c].astype(float), 4, 1)).max() for c in (0, 1)) + 1e-12)
def dyn(y): m, s = y.mean(1), (y[:, 0] - y[:, 1]) / 2; e = np.mean(m ** 2 + s ** 2); return 10 * np.log10(e), 10 * np.log10(np.mean(s ** 2) / e + 1e-12)
xv = wavfile.read(voc)[1].astype(float); print(f'factory presets on {os.path.basename(voc)} (input true peak {tp(xv):.1f} dBTP): true peak, level against dry, side level')
for n in names:
    m = n.replace(' ', '_'); a, b = (wavfile.read(f'{W}/{e}p_{m}.wav')[1].astype(float) for e in 'bn'); d = dyn(xv)[0]
    print(f'  {n:22s} 1.0 {tp(a):6.1f} {dyn(a)[0] - d:+5.1f} {dyn(a)[1]:6.1f}   2.0 {tp(b):6.1f} {dyn(b)[0] - d:+5.1f} {dyn(b)[1]:6.1f}{"   OVER -1" if tp(b) > -1 else ""}')
