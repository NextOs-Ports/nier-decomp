#!/usr/bin/env python3
"""quem.py trace.gz TID: enquanto a thread está pronta (R) e sem CPU, quem roda em cada núcleo (tempo por thread)."""
import gzip,re,sys,collections
f,tid=sys.argv[1],sys.argv[2]
sw=re.compile(r'\s*(.+?)-(\d+)\s+\[(\d+)\] \S+\s+([\d.]+): (sched_switch|sched_waking): (.*)')
oncpu={};lastt=None;ready=False;acc=collections.Counter();tot=0.;cpus=set();nm={}
for l in gzip.open(f,'rt',errors='replace'):
    m=sw.match(l)
    if not m: continue
    comm,pid,cpu,t,ev,rest=m.groups();t=float(t);cpus.add(cpu)
    if ready and lastt is not None:
        dt=t-lastt;tot+=dt
        for c,p in oncpu.items(): acc[p]+=dt
    lastt=t
    if ev=='sched_switch':
        a=re.search(r'prev_pid=(\d+) prev_prio=\S+ prev_state=(\S+) ==> next_comm=(.+) next_pid=(\d+) next_prio=(\d+)',rest)
        if not a: continue
        nm[a[4]]=a[3]+'/'+a[5];oncpu[cpu]=a[4]
        if a[1]==tid: ready=a[2].startswith('R')
        if a[4]==tid: ready=False
    else:
        a=re.search(r'pid=(\d+) ',rest)
        if a and a[1]==tid: ready=True
print(f'lógica pronta e sem CPU: {tot*1000:.0f} ms; núcleos ocupados por (ms somados nos {len(cpus)} núcleos):')
for p,v in acc.most_common(15): print(f'  {1000*v:7.0f} ms  {nm.get(p,p)}-{p}')
