#!/usr/bin/env python3
"""ciclos.py trace.gz TID: divide a thread em ciclos sono→sono (um por quadro na lógica) e mostra CPU, fila e duração."""
import gzip,re,sys
f,tid=sys.argv[1],sys.argv[2]
sw=re.compile(r'\s*(.+?)-(\d+)\s+\[(\d+)\] \S+\s+([\d.]+): (sched_switch|sched_waking): (.*)')
state='?';since=None;cyc=[];cur=None
for l in gzip.open(f,'rt',errors='replace'):
    m=sw.match(l)
    if not m: continue
    comm,pid,cpu,t,ev,rest=m.groups();t=float(t)
    if ev=='sched_switch':
        a=re.search(r'prev_pid=(\d+) prev_prio=\S+ prev_state=(\S+) ==> next_comm=.+ next_pid=(\d+)',rest)
        if not a: continue
        if a[1]==tid:
            if cur is not None and since is not None: cur['cpu']+=t-since
            if a[2].startswith('R'): state='R';since=t
            else:
                state='S';since=t
                if cur is not None: cur['fim']=t;cyc.append(cur)
                cur=None
        elif a[3]==tid:
            if cur is not None and state=='R' and since is not None: cur['fila']+=t-since
            if cur is None: cur={'ini':t,'cpu':0.,'fila':0.,'acordou':0.}
            state='X';since=t
    else:
        a=re.search(r'pid=(\d+) ',rest)
        if a and a[1]==tid and state=='S' and since is not None:
            state='R';since=t
            cur={'ini':t,'cpu':0.,'fila':0.,'acordou':t}
cyc=[c for c in cyc if 'fim' in c]
print(f'{len(cyc)} ciclos')
d=sorted(cyc,key=lambda c:c['fim']-c['ini'])
def row(c): return f"dur {1000*(c['fim']-c['ini']):6.1f} ms  cpu {1000*c['cpu']:6.1f}  fila {1000*c['fila']:5.1f}"
n=len(d)
for q in (.1,.5,.9):
    c=d[int(q*(n-1))]; print(f'p{int(q*100)}', row(c))
print('5 mais longos:'); [print('  ',row(c)) for c in d[-5:]]
import statistics
print(f"média cpu {1000*statistics.mean(c['cpu'] for c in cyc):.1f} fila {1000*statistics.mean(c['fila'] for c in cyc):.1f} dur {1000*statistics.mean(c['fim']-c['ini'] for c in cyc):.1f}")
