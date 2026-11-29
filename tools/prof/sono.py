#!/usr/bin/env python3
"""sono.py trace.gz TID: por que a thread dorme e quem a acorda (ftrace sched_switch/sched_waking)."""
import gzip,re,sys,collections
f,tid=sys.argv[1],sys.argv[2]
sw=re.compile(r'\s*(.+?)-(\d+)\s+\[\d+\] \S+\s+([\d.]+): (sched_switch|sched_waking): (.*)')
slept=None;dur=[];wak=collections.Counter();wakdur=collections.defaultdict(float);t0=t1=None;st=collections.Counter()
for l in gzip.open(f,'rt',errors='replace'):
    m=sw.match(l)
    if not m: continue
    comm,pid,t,ev,rest=m.groups();t=float(t);t0=t0 or t;t1=t
    if ev=='sched_switch':
        a=re.search(r'prev_pid=(\d+) prev_prio=\S+ prev_state=(\S+)',rest)
        if a and a[1]==tid and not a[2].startswith('R'): slept=(t,a[2]);st[a[2]]+=1
    else:
        a=re.search(r'pid=(\d+) ',rest)
        if a and a[1]==tid and slept:
            d=t-slept[0];dur.append(d);k=re.sub(r'\d+$','',comm)+'-'+pid;wak[k]+=1;wakdur[k]+=d;slept=None
T=t1-t0;dur.sort();n=len(dur)
print(f'janela {T:.2f} s; sonos {n} ({n/T:.0f}/s), estados {dict(st)}; tempo dormindo {100*sum(dur)/T:.1f}%')
if n:
    for q in (.5,.9,.99): print(f'  p{int(q*100)} {1000*dur[int(q*(n-1))]:.3f} ms')
    for lim in (.0001,.0005,.002,.01):
        s=[d for d in dur if d<lim]; print(f'  <{lim*1000:g} ms: {len(s)} sonos, {100*sum(s)/T:.1f}% do tempo')
print('quem acorda (vezes, % do tempo dormindo antes):')
for k,c in wak.most_common(12): print(f'  {c:5d} {100*wakdur[k]/T:5.1f}%  {k}')
