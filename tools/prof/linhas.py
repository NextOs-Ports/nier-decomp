#!/usr/bin/env python3
"""linhas.py cpu.json ELF TID SIMBOLO [llvm-symbolizer]: amostras de um símbolo por linha de fonte (build com -gline-tables-only)."""
import json,sys,subprocess,re,collections
prof=json.load(open(sys.argv[1]));elf=sys.argv[2];tid=int(sys.argv[3]);want=sys.argv[4];sy=sys.argv[5] if len(sys.argv)>5 else 'llvm-symbolizer'
ph=subprocess.check_output(['llvm-readelf','-lW',elf],text=True)
loads=[(int(m[1],16),int(m[2],16),int(m[3],16)) for m in re.finditer(r'LOAD\s+(0x\w+)\s+(0x\w+)\s+0x\w+\s+(0x\w+)',ph)]
maps=[]
for l in prof['maps'].splitlines():
    p=l.split(None,5)
    if len(p)==6 and p[5].rsplit('/',1)[-1].startswith('nier'):
        a,b=(int(x,16) for x in p[0].split('-'));maps.append((a,b,int(p[2],16)))
def va(pc):
    for a,b,off in maps:
        if a<=pc<b:
            fo=pc-a+off
            for o,v,fs in loads:
                if o<=fo<o+fs: return fo-o+v
cnt=collections.Counter()
for s in prof['pcs']:
    if s['tid']==tid:
        v=va(int(s['pc'],16))
        if v is not None: cnt[v]+=s['count']
addrs=sorted(cnt);out=subprocess.run([sy,'--obj='+elf,'--inlining=false','--functions=linkage']+[hex(a) for a in addrs],capture_output=True,text=True).stdout.strip().split('\n\n')
lines=collections.Counter();tot=0
for a,blk in zip(addrs,out):
    p=blk.split('\n')
    if len(p)>=2 and want in p[0]: lines[p[1].rsplit('/',1)[-1]]+=cnt[a];tot+=cnt[a]
print(f'{want}: {tot} amostras')
for k,c in lines.most_common(int(__import__("os").environ.get("TOP","25"))): print(f'  {c:4d} {100*c/max(tot,1):4.1f}% {k}')
