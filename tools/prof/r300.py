#!/usr/bin/env python3
"""r300.py cpu.json elf functions.json saida_dir [hz_wall]
Ranking das funções guest TRADUZIDAS (status != verified) por amostras de NIER_CPU_PROFILE, por thread.
Cada amostra vai para o quadro guest MAIS INTERNO da pilha de inline (llvm-symbolizer --inlines): uma função pequena
inlinada pelo LTO conta para ela mesma, não para quem a engoliu. Helpers do host (ld32, simde...) dentro dela contam
para a função guest que os contém.
Threads: LOGICA = onde roda 825C3C20; SOM = onde roda o reverb 824E1800; GRAVACAO = onde roda nier::render::RecordDraw;
as demais com amostra guest entram em OUTRAS (com o nome/tid da thread).
Saída: LISTA-LOGICA.txt, LISTA-SOM.txt, LISTA-GRAVACAO.txt, LISTA-OUTRAS.txt."""
import json, bisect, subprocess, collections, re, sys, os
prof = json.load(open(sys.argv[1])); elf = sys.argv[2]
inv = {f['name']: f for f in json.load(open(sys.argv[3]))['functions']}
out = sys.argv[4]; os.makedirs(out, exist_ok=True)
ph = subprocess.check_output(['llvm-readelf', '-lW', elf], text=True)
loads = [(int(m[1], 16), int(m[2], 16), int(m[3], 16)) for m in
         re.finditer(r'LOAD\s+(0x\w+)\s+(0x\w+)\s+0x\w+\s+(0x\w+)', ph)]
maps = []
for l in prof['maps'].splitlines():
    p = l.split(None, 5)
    if len(p) < 6: continue
    a, b = (int(x, 16) for x in p[0].split('-')); maps.append((a, b, int(p[2], 16), p[5]))
def va_of(pc):
    for a, b, off, name in maps:
        if a <= pc < b:
            if not name.rsplit('/', 1)[-1].startswith('nier'): return None, 'HOST:' + name.rsplit('/', 1)[-1]
            fo = pc - a + off
            for o, v, fs in loads:
                if o <= fo < o + fs: return fo - o + v, None
            return None, 'nier?'
    return None, 'HOST:anon'
pcs = {}
for s in prof['pcs']:
    pc = int(s['pc'], 16)
    if pc not in pcs: pcs[pc] = va_of(pc)
vas = sorted({v for v, _ in pcs.values() if v is not None})
res = subprocess.run(['llvm-symbolizer', '--inlines', '--no-demangle', '--functions=linkage', '--obj=' + elf],
                     input='\n'.join(hex(v) for v in vas) + '\n', capture_output=True, text=True).stdout
blocks = res.strip('\n').split('\n\n')
rx = re.compile(r'^(?:__imp__)?(sub_8[0-9A-F]{7})$')
inner = {}   # va -> (guest innermost, host innermost name)
for va, blk in zip(vas, blocks):
    ls = blk.split('\n'); funcs = ls[0::2]
    g = next((rx.match(f).group(1) for f in funcs if rx.match(f)), None)
    host = funcs[0] if funcs else '?'
    inner[va] = (g, host)
tn = {t['tid']: t['name'] for t in prof['threads']}
per = collections.defaultdict(collections.Counter)   # tid -> guest -> amostras
hostc = collections.defaultdict(collections.Counter)
tot = collections.Counter()
for s in prof['pcs']:
    va, h = pcs[int(s['pc'], 16)]; t = s['tid']; c = s['count']; tot[t] += c
    if va is None: hostc[t][h] += c; continue
    g, hn = inner[va]
    if g: per[t][g] += c
    else: hostc[t][hn] += c
hz = prof['hz']; wall = float(sys.argv[5]) if len(sys.argv) > 5 else prof['wall_seconds']
nucleo = hz * wall   # amostras que um núcleo inteiro daria
def has(t, k): return per[t][k] > 0 or any(k in n for n in hostc[t])
role = {}
for t in tot:
    if per[t]['sub_825C3C20'] > 0: role[t] = 'LOGICA'
    elif per[t]['sub_824E1800'] > 0 or any('audio_comb' in n or '824E1800' in n for n in hostc[t]): role[t] = 'SOM'
    elif any('RecordDraw' in n for n in hostc[t]): role[t] = 'GRAVACAO'
cab = lambda t: (f"# thread {tn.get(t)} tid {t}: {tot[t]} amostras = {100*tot[t]/nucleo:.1f} % de um núcleo; "
                 f"guest {sum(per[t].values())}, traduzidas {sum(v for k, v in per[t].items() if inv.get(k, {}).get('status') != 'verified')}")
def linhas(t, minimo):
    r = []
    for g, v in per[t].most_common():
        f = inv.get(g, {}); st = f.get('status', '?')
        if st == 'verified' or v < minimo: continue
        r.append((g, f.get('size', 0), v, 100 * v / tot[t], 100 * v / nucleo, st))
    return r
fmt = "{:<10} {:>6} {:>6} {:>6.2f} {:>6.2f}  {}"
head = "endereço   tamanho amostr %thread %núcleo status   (chamadas/quadro: n/d no amostrador)"
for papel in ('LOGICA', 'SOM', 'GRAVACAO'):
    ts = [t for t in role if role[t] == papel]
    with open(f"{out}/LISTA-{papel}.txt", 'w') as fo:
        fo.write(f"# {papel}: perfil {sys.argv[1]} ({wall:.0f} s a {hz} Hz), binário {os.path.basename(elf)}\n")
        if not ts: fo.write("# (thread não encontrada neste perfil)\n")
        for t in ts:
            fo.write(cab(t) + "\n" + head + "\n")
            for g, sz, v, pt, pn, st in linhas(t, 2): fo.write(fmt.format(g[4:], sz, v, pt, pn, st) + "\n")
with open(f"{out}/LISTA-OUTRAS.txt", 'w') as fo:
    fo.write(f"# OUTRAS threads com guest (perfil {sys.argv[1]}): só funções com >= 2 amostras\n")
    for t in sorted((t for t in tot if t not in role and per[t]), key=lambda t: -sum(per[t].values())):
        l = linhas(t, 2)
        if not l: continue
        fo.write("\n" + cab(t) + "\n" + head + "\n")
        for g, sz, v, pt, pn, st in l: fo.write(fmt.format(g[4:], sz, v, pt, pn, st) + "\n")
for t in sorted(tot, key=lambda t: -tot[t])[:12]:
    print(f"{role.get(t, '-'):9} {tn.get(t)} tid {t}: {100*tot[t]/nucleo:5.1f} % núcleo, guest {sum(per[t].values())}, "
          f"traduzidas>=2: {len(linhas(t, 2))}")
