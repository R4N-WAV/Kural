#!/usr/bin/env python3
"""Clip means of lock / missing / different / joint for real-vocal runs.  sumv.py <work> <tag>..."""
import json,sys,numpy as np
for t in sys.argv[2:]:
    d=json.load(open(f'{sys.argv[1]}/{t}.json')); k=('lock','miss','diff','joint','grid','flips','peak')
    a=np.array([[r[q] for q in k] for r in d.values()]); m=a.mean(0); q=np.median(a,0)
    print(f'{t:16s} clips {len(a)}  mean lock {m[0]:.2f} miss {m[1]:.2f} diff {m[2]:.2f} joint {m[3]:.2f} grid {m[4]:.2f} | median {q[0]:.2f}/{q[1]:.2f}/{q[2]:.2f}/{q[3]:.2f} | worst joint {a[:,3].min():.1f} peak {a[:,6].max():.1f}')
