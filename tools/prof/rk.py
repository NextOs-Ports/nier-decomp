import json,bisect,subprocess,collections,re,sys
prof=json.load(open(sys.argv[1])); elf=sys.argv[2]; N=int(sys.argv[3]) if len(sys.argv)>3 else 30
inv={f['name']:f for f in json.load(open('progress/functions.json'))['functions']}
syms=[]
for l in subprocess.check_output(['llvm-nm','-C','-n','-S','--defined-only',elf],text=True).splitlines():
    p=l.split(None,3)
    if len(p)==4 and p[2] in 'tTwW': syms.append((int(p[0],16),int(p[1],16),p[3]))
syms.sort();starts=[s[0] for s in syms]
ph=subprocess.check_output(['llvm-readelf','-lW',elf],text=True)
loads=[(int(m[1],16),int(m[2],16),int(m[3],16)) for m in re.finditer(r'LOAD\s+(0x\w+)\s+(0x\w+)\s+0x\w+\s+(0x\w+)',ph)]
maps=[]
for l in prof['maps'].splitlines():
    p=l.split(None,5)
    if len(p)<6: continue
    a,b=(int(x,16) for x in p[0].split('-'));maps.append((a,b,int(p[2],16),p[5]))
def sym(pc):
    for a,b,off,name in maps:
        if a<=pc<b:
            base=name.rsplit('/',1)[-1]
            if not base.startswith('nier'): return 'HOST:'+base
            fo=pc-a+off
            for o,v,fs in loads:
                if o<=fo<o+fs:
                    va=fo-o+v;i=bisect.bisect_right(starts,va)-1
                    if i>=0 and va<syms[i][0]+max(syms[i][1],1): return syms[i][2]
            return 'nier?'
    return 'HOST:anon'
tn={t['tid']:t['name'] for t in prof['threads']}
per=collections.defaultdict(collections.Counter)
for s in prof['pcs']: per[s['tid']][sym(int(s['pc'],16))]+=s['count']
for tid,c in sorted(per.items(),key=lambda x:-sum(x[1].values()))[:5]:
    n=sum(c.values()); g=sum(v for k,v in c.items() if re.match(r'sub_8',k)); ver=sum(v for k,v in c.items() if inv.get(k,{}).get('status')=='verified')
    print(f"\n== {tn.get(tid)} tid {tid}: {n} amostras; guest {g} (nativas {ver})")
    for k,v in c.most_common(N): print(f"  {v:5d} {100*v/n:4.1f}% {k[:90]} {'[nativa]' if inv.get(k,{}).get('status')=='verified' else ''} {inv.get(k,{}).get('size','')}")
