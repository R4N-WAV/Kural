#!/usr/bin/env python3
"""Renders the probe set through KuralRender and scores it with the reference capture's own measures
(YIN evaluator with a 40 ms window, 5 ms hop; lock / missing / different; switch offsets; spurs; vowels).

    python3 qa.py run  <KuralRender> <probes dir> <work dir> <tag> [--engine N] [--set id=v;..] [--only a,b] [--vocals dir]
    python3 qa.py show <work dir> <tag> [<tag> ...]        side-by-side table
The evaluator is separate from Kural's own detector on purpose.
"""
import argparse, glob, json, os, subprocess
import numpy as np
from multiprocessing import Pool
from scipy.io import wavfile
from scipy.signal import correlate, resample_poly

FMIN = {1, 2, 4, 6, 8, 9, 11}


def yin(x, fs, thr=.15, floor=55, win=.040):
    W, H, L = int(win * fs), round(.005 * fs), int(fs // floor) + 2
    pad = (W + L) // 2
    n = (len(x) + H - 1) // H
    y = np.concatenate([np.zeros(pad), x, np.zeros(W + 2 * L + H)])
    N = 1
    while N < 2 * W + L: N *= 2
    f0 = np.zeros(n); lo = int(fs // 1400)
    lag = np.arange(1, L + 1)
    for a in range(0, n, 256):
        i = np.arange(a, min(n, a + 256))
        fr = np.lib.stride_tricks.sliding_window_view(y, W + L)[i * H]
        c2 = np.concatenate([np.zeros((len(i), 1)), np.cumsum(fr ** 2, 1)], 1)
        A = np.fft.rfft(fr[:, :W], N); B = np.fft.rfft(fr, N)
        R = np.fft.irfft(np.conj(A) * B, N)[:, 1:L + 1]
        e0 = c2[:, W][:, None]
        et = np.stack([c2[:, np.minimum(k + W, W + L)] - c2[:, k] for k in lag], 1)
        d = np.maximum(e0 + et - 2 * R, 0)
        q = lag * d / (np.cumsum(d, 1) + 1e-20)
        below = q < thr; below[:, :lo - 1] = False
        ok = below.any(1) & (e0[:, 0] / W > 1e-9)
        first = below.argmax(1)
        for k in np.nonzero(ok)[0]:
            t = first[k]; row = q[k]
            while t + 1 < L and row[t + 1] < row[t]: t += 1
            off = 0.
            if 0 < t < L - 1:
                l, m, r = d[k, t - 1], d[k, t], d[k, t + 1]; den = l - 2 * m + r
                if den > 0: off = float(np.clip(.5 * (l - r) / den, -1, 1))
            f0[i[k]] = fs / (t + 1 + off)
    return f0


def midi(f): 
    with np.errstate(divide='ignore'): return np.where(f > 0, 69 + 12 * np.log2(np.maximum(f, 1e-9) / 440), np.nan)


def nearest(p, pcs=None):
    if pcs is None: return np.round(p)
    g = np.array([m for m in range(0, 128) if m % 12 in pcs], float)
    o = np.full(p.shape, np.nan); v = ~np.isnan(p)
    o[v] = g[np.argmin(np.abs(p[v][:, None] - g[None]) - 1e-9 * (np.arange(len(g)) == -1), 1)]
    return o


def env_lag(x, y, fs):
    k = fs // 1000; m = min(len(x), len(y)) // k
    a = np.sqrt((x[:m * k].reshape(m, k) ** 2).mean(1)); b = np.sqrt((y[:m * k].reshape(m, k) ** 2).mean(1)); a = a - a.mean(); b = b - b.mean()
    if a.std() < 1e-9 or b.std() < 1e-9: return 0
    c = correlate(b, a, 'full')[m - 1 - 250:m + 250]; l = int(np.argmax(c)) - 250
    return l if abs(l) <= 60 else 0


def lock(x, y, fs, pcs=None, fx=None, zero=False):
    pin = midi(yin(x, fs) if fx is None else fx); pout = midi(yin(y, fs)); n = min(len(pin), len(pout)); pin = pin[:n]
    lag = 0 if zero else round(env_lag(x, y, fs) / 5)
    pout = pout[np.clip(np.arange(n) + lag, 0, n - 1)]
    v = ~np.isnan(pin); el = np.convolve(v, np.ones(13), 'same') >= 12.5
    val = el & ~np.isnan(pout); Q = nearest(pout, pcs); Qi = nearest(pin, pcs); e = np.abs(100 * (pout - Q))
    lk = val & (e <= 10); same = Q == Qi
    ne, nv = max(1, el.sum()), max(1, val.sum())
    # dry pitch of the output's own flips: note changes per second of eligible material
    qq = Q[val]; flips = int((np.abs(np.diff(qq)) > 0).sum())
    return dict(n=int(el.sum()), lock=100 * lk.sum() / nv, miss=100 * (1 - val.sum() / ne), diff=100 * (val & ~same).sum() / nv,
                joint=100 * (lk & same).sum() / ne, grid=float(np.nanmedian(e[val])) if val.any() else 0., flips=flips, lag=lag * 5)


def switches(truth, y, fs, up):
    p = midi(yin(y, fs)); n = min(len(p), len(truth)); p, d = p[:n], truth[:n]; o = []
    for b in (56.5, 57.5, 58.5, 59.5):
        w = np.nonzero((np.abs(d - b) < .45) & ~np.isnan(p))[0]
        h = [i for i in w if (p[i] > b if up else p[i] < b)]
        if h: o.append(100 * (d[h[0]] - b))
        else: o.append(np.nan)
    return o


def residual(seg, fs, N=131072):
    X = np.abs(np.fft.rfft(seg * np.hanning(len(seg)), N)) ** 2; k = int(np.argmax(X[1:-1])) + 1
    l, m, r = np.log(X[k - 1:k + 2] + 1e-30) / 2; d = l - 2 * m + r; k2 = k + (.5 * (l - r) / d if d < 0 else 0)
    f = np.arange(len(X)) * fs / N
    return 10 * np.log10(X[np.abs(f - k2 * fs / N) > 15].sum() / X.sum() + 1e-15)


def bands(seg, fs):
    N = max(8192, len(seg)); X = np.abs(np.fft.rfft(seg * np.hanning(len(seg)), N)) ** 2; f = np.arange(len(X)) * fs / N
    b = np.array([X[(f >= 400 * i) & (f < 400 * (i + 1))].sum() for i in range(15)]); return 10 * np.log10(np.maximum(10 ** -5.5, b / b.sum()))


def score(job):
    probe, inp, out, tag = job
    fs, x = wavfile.read(inp); _, y = wavfile.read(out); x = x.astype(float); y = y.astype(float)
    if x.ndim == 1: x = np.stack([x, x], 1)
    r = {'peak': float(20 * np.log10(np.abs(y).max() + 1e-12)), 'finite': bool(np.isfinite(y).all())}
    tf = os.path.join(os.path.dirname(inp), 'truth', probe + '.npz')
    b = probe.split('_')[0] if not probe.startswith('st_') else probe
    yl, xl = y[:, 0], x[:, 0]
    if not os.path.exists(tf):                               # a real vocal
        meta = json.load(open(inp[:-4] + '.json')); r.update(lock(xl, yl, fs, set(meta['pcs']) if '_fsm' in tag or 'scale' in tag else None)); return probe, r
    z = np.load(tf); ev, lab, tr = z['ev'], z['lab'], z['midi'].astype(float)
    def cut(e, a, d): i = int((ev[e][0] + a) * fs); return slice(i, i + int(d * fs))
    if b.startswith('glide'):
        o = switches(tr, yl, fs, 'dn' not in b); r['offs'] = o; r['switch'] = float(np.nanmedian(np.abs(o))) if not np.isnan(o).all() else 99.; r['lost'] = int(np.isnan(o).sum())
    elif b == 'sines' or b.startswith('sine'):
        r['res'] = [residual(yl[cut(e, ev[e][1] / 2 - .18, .36)], fs) for e in range(len(ev))]
    elif b == 'vowels':
        d = []
        for e in range(len(ev)):
            s = cut(e, ev[e][1] / 2 - .18, .36); q = bands(yl[s], fs) - bands(xl[s], fs); d.append(float(np.sqrt(np.mean((q - q.mean()) ** 2))))
        r['vowel'] = float(np.median(d)); r['vowel_each'] = d
    elif b in ('vib', 'vibrate'):
        p = midi(yin(yl, fs)); pd = midi(yin(xl, fs)); r['ratio'] = []
        for e in range(len(ev)):
            w = str(lab[e]); f = 5.5 if b == 'vib' else float(w.split('Hz')[0])
            i = np.arange(int((ev[e][0] + .2) / .005), int((ev[e][0] + ev[e][1] - .1) / .005)); t = i * .005; g = []
            for q in (p, pd):
                v = ~np.isnan(q[i]); A = np.stack([np.ones(v.sum()), t[v], np.sin(2 * np.pi * f * t[v]), np.cos(2 * np.pi * f * t[v])], 1); c = np.linalg.lstsq(A, q[i][v], rcond=None)[0]; g.append(np.hypot(c[2], c[3]))
            r['ratio'].append(float(g[0] / g[1]))
    elif b == 'boundary':
        p = midi(yin(yl, fs)); r['flips'] = []
        for e in range(4):
            i = np.arange(int((ev[e][0] + .1) / .005), int((ev[e][0] + 2.4) / .005)); q = p[i]; q = q[~np.isnan(q)] > 57.5; r['flips'].append(int((q[1:] != q[:-1]).sum()))
    elif b in ('step', 'rev'):
        p = midi(yin(yl, fs)); r['ms'] = []
        for e in range(len(ev)):
            t0 = ev[e][0] + (.45 if b == 'step' else .8); goal = 57 + int(str(lab[e])[4:]) if b == 'step' else 57.; i = int(round(t0 / .005))
            ok = np.abs(p[i:i + 106] - goal) <= .1; run = [k for k in range(100) if ok[k:k + 5].all()]
            r['ms'].append(5. * run[0] if run else -1.)
    elif b.startswith('st_'):
        s = slice(int(2.2 * fs), int(7.8 * fs)); a = y[s]; M, S = a.mean(1), (a[:, 0] - a[:, 1]) / 2; E = np.mean(M ** 2 + S ** 2) + 1e-30
        c = np.mean(a[:, 0] * a[:, 1]) / np.sqrt(np.mean(a[:, 0] ** 2) * np.mean(a[:, 1] ** 2) + 1e-30)
        xs = x[s]; r.update(gain=float(10 * np.log10(E / np.mean(((xs[:, 0] + xs[:, 1]) / 2) ** 2 + ((xs[:, 0] - xs[:, 1]) / 2) ** 2))), side=float(10 * np.log10(np.mean(S ** 2) / E + 1e-20)), corr=float(c),
                          L=float(10 * np.log10(np.mean(a[:, 0] ** 2) + 1e-20)), R=float(10 * np.log10(np.mean(a[:, 1] ** 2) + 1e-20)))
    else:
        low = dict(floor=28, win=.070) if b.startswith('bass') else {}      # extended-range evaluator, labelled as such
        r.update(lock(xl, yl, fs) if not low else {})
        p = midi(yin(yl, fs, **low)); g = []
        if b in ('register', 'bass', 'bassoff', 'intune', 'weakf0', 'breath', 'rough'):
            fsr = []
            for e in range(len(ev)):
                i = np.arange(int((ev[e][0] + .15) / .005), int((ev[e][0] + ev[e][1] - .1) / .005)); q = p[i]; tq = tr[np.minimum(i, len(tr) - 1)]
                fsr.append(float(np.mean(np.abs(q - np.round(tq)) <= .1)) if len(i) else 0.)
            r['on_note'] = [round(100 * v) for v in fsr]
            r['level'] = [round(float(20 * np.log10(np.std(yl[cut(e, .1, ev[e][1] - .2)]) / np.std(xl[cut(e, .1, ev[e][1] - .2)]))), 1) for e in range(len(ev))]
        if b == 'conson':
            r['cons'] = {k: float(np.median([10 * np.log10(np.mean(yl[cut(e, 0, ev[e][1])] ** 2) / np.mean(xl[cut(e, 0, ev[e][1])] ** 2)) for e in range(len(ev)) if str(lab[e]) == k])) for k in ('sh', 'sibilant', 'plosive', 'vowel')}
    return probe, r


HARD = 'scale=7;tuneOn=1;retune=0;tuneVibrato=0'
STATES = {'hard': HARD, 'kept': 'scale=7;tuneOn=1;retune=0;tuneVibrato=100', 'nat': 'scale=7;tuneOn=1;retune=25;tuneVibrato=100'}


def run(a):
    os.makedirs(f'{a.work}/{a.tag}', exist_ok=True)
    jobs, meta = [], []
    wav = sorted(glob.glob(f'{a.probes}/*.wav')); only = set(a.only.split(',')) if a.only else None
    base = STATES.get(a.state, a.state)
    for w in wav:
        n = os.path.basename(w)[:-4]
        if only and n not in only: continue
        s = base
        mj = w[:-4] + '.json'
        if os.path.exists(mj) and 'scale' in a.tag:
            m = json.load(open(mj)); s = s.replace('scale=7', f"scale={m['scale']}") + f";key={m['key']}"
        out = f'{a.work}/{a.tag}/{n}.wav'
        jobs.append(f'{w}|{out}|{a.block}|{s};{a.set}|{a.events}|{f"engine={a.engine}" if a.engine else ""};{f"lab={a.lab}" if a.lab else ""}'); meta.append((n, w, out, a.tag))
    procs = []
    for k in range(4):
        lf = f'{a.work}/{a.tag}/jobs{k}.txt'; open(lf, 'w').write('\n'.join(jobs[k::4]))
        procs.append(subprocess.Popen([a.bin, 'jobs', os.path.abspath(lf)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True))
    log = ''.join(p.communicate()[0] for p in procs)
    if 'FAIL' in log or 'unknown' in log or any(p.returncode for p in procs): print(log)
    with Pool(4) as pool: res = dict(pool.imap_unordered(score, meta))
    json.dump(res, open(f'{a.work}/{a.tag}.json', 'w'), indent=1, default=float)
    show(a.work, [a.tag])


def cell(r):
    f = lambda v: f'{v:.1f}' if isinstance(v, float) else str(v)
    o = []
    for k, v in r.items():
        if k in ('vowel_each', 'finite', 'n', 'lag', 'offs') or (k == 'peak' and v < 0): continue
        if isinstance(v, list): o.append(k + ' ' + '/'.join(f(q) for q in v))
        elif isinstance(v, dict): o.append(k + ' ' + ' '.join(f'{q}{f(w)}' for q, w in v.items()))
        else: o.append(k + ' ' + f(v))
    return '  '.join(o)


def show(work, tags):
    d = {t: json.load(open(f'{work}/{t}.json')) for t in tags}
    for p in sorted(set().union(*d.values())):
        for t in tags:
            if p in d[t]: print(f'{p:14.14s} {t:12.12s} {cell(d[t][p])}')


if __name__ == '__main__':
    p = argparse.ArgumentParser(); sp = p.add_subparsers(dest='c')
    r = sp.add_parser('run'); [r.add_argument(x) for x in ('bin', 'probes', 'work', 'tag')]
    r.add_argument('--engine', default=''); r.add_argument('--set', default=''); r.add_argument('--only', default=''); r.add_argument('--state', default='hard'); r.add_argument('--block', default='256'); r.add_argument('--events', default=''); r.add_argument('--lab', default='')
    s = sp.add_parser('show'); s.add_argument('work'); s.add_argument('tags', nargs='+')
    a = p.parse_args()
    run(a) if a.c == 'run' else show(a.work, a.tags)
