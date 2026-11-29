#!/usr/bin/env python3
"""ordem.py cpu.json elf perfil.profdata llvm-profdata llvm-nm > saida
Ordem de ligação das funções (--symbol-ordering-file) a partir do perfil do jogo: agrupa por thread as amostradas em
NIER_CPU_PROFILE (quente primeiro) e, depois, as de contagem alta no PGO que o amostrador não pegou."""
import json,bisect,subprocess,collections,re,sys
cpu,elf,pd,LP,NM=sys.argv[1:6]
ph=subprocess.check_output(['llvm-readelf','-lW',elf],text=True)
loads=[(int(m[1],16),int(m[2],16),int(m[3],16)) for m in re.finditer(r'LOAD\s+(0x\w+)\s+(0x\w+)\s+0x\w+\s+(0x\w+)',ph)]
syms=[]
for l in subprocess.check_output([NM,'--defined-only','-S','-n',elf],text=True).splitlines():
    p=l.split()
    if len(p)>=4 and p[2] in 'tTwW': syms.append((int(p[0],16),int(p[1],16),p[3]))
starts=[s[0] for s in syms]
prof=json.load(open(cpu)); maps=[]
for l in prof['maps'].splitlines():
    p=l.split(None,5)
    if len(p)<6: continue
    a,b=(int(x,16) for x in p[0].split('-')); maps.append((a,b,int(p[2],16),p[5]))
def sym(pc):
    for a,b,off,n in maps:
        if a<=pc<b:
            if not n.rsplit('/',1)[-1].startswith('nier'): return None
            fo=pc-a+off
            for o,v,fs in loads:
                if o<=fo<o+fs:
                    i=bisect.bisect_right(starts,fo-o+v)-1
                    if i>=0 and fo-o+v<starts[i]+max(syms[i][1],4): return syms[i][2]
    return None
th=collections.defaultdict(collections.Counter); tot=collections.Counter()
for s in prof['pcs']:
    n=sym(int(s['pc'],16))
    if n: th[n][s['tid']]+=s['count']; tot[s['tid']]+=s['count']
order=[]
for t,_ in tot.most_common():
    mine=[n for n,c in th.items() if c.most_common(1)[0][0]==t]
    order+=sorted(mine,key=lambda n:-sum(th[n].values()))
seen=set(order); have={s[2] for s in syms}
cnt={}; name=None
for l in subprocess.check_output([LP,'show','--all-functions','--counts',pd],text=True).splitlines():
    m=re.match(r'  (\S.*):$',l)
    if m: name=m[1].split(';')[-1]
    m=re.match(r'    Block counts: \[(\d+)',l)
    if m and name: cnt[name]=int(m[1])
rest=[n for n in sorted(cnt,key=lambda n:-cnt[n]) if cnt[n]>=1000 and n in have and n not in seen]
for n in order+rest: print(n)
size={s[2]:s[1] for s in syms}
print(len(order),'amostradas',sum(size[n] for n in order)//1024,'KiB; PGO',len(rest),sum(size[n] for n in rest)//1024,'KiB',file=sys.stderr)
