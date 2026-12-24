#!/usr/bin/env python3
"""Every input type on every reference track, grouped by register.  inputtypes.py <TrackerEval> <list.txt> <work dir>"""
import subprocess,numpy as np,collections,sys
from multiprocessing import Pool
X,F,W=sys.argv[1:4]; L=[l.split() for l in open(F)]
names=['Auto','Soprano','Alto/Tenor','Low Male','Instrument','Bass Inst']
def go(a):
    k,t=a; f=f'{W}/ty{k}_{t}.txt'; open(f,'w').write(' '.join(L[k])+'\n'); o=subprocess.run([X,f,str(t),'v'],capture_output=True,text=True).stdout
    r=[l for l in o.splitlines() if ' 1 voiced' in l][0].split(); return k,t,float(r[3]),float(r[5]),float(r[7])
def med(k): d=np.genfromtxt(L[k][2],delimiter=',',skip_header=1); v=d[:,1]; v=v[v>0]; return float(np.median(v)) if len(v) else 0
with Pool(4) as p: R=p.map(go,[(k,t) for k in range(len(L)) for t in range(6)]); M=p.map(med,range(len(L)))
G=collections.OrderedDict([('low  <150 Hz',(0,150)),('mid 150-300',(150,300)),('high >300',(300,2000))])
for g,(a,b) in G.items():
    ks=[k for k in range(len(L)) if a<=M[k]<b]; print(g,len(ks),'tracks: voiced / gross / octave %')
    for t in range(6): v=np.array([r[2:] for r in R if r[0] in ks and r[1]==t]); print('   %-11s'%names[t],'%.2f / %.2f / %.2f'%tuple(v.mean(0)))
