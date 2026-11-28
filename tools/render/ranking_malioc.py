#!/usr/bin/env python3
"""Ranking de custo de GPU por programa, no PC, para a Mali-G31 do Aquário.

Roda o banco de replay Vulkan no modo Mali (NIER_MALI_LIKE=1) com NXGL_PIPESTATS (pixels de PS por programa) e
NXGL_DUMP_DIR (fontes convertidas), compila cada PS com glslang e mede os ciclos no malioc (Mali-G31, Vulkan).
custo = pixels x ciclos (A ou T, o maior). Uso: ranking_malioc.py BANCO FRAME.bin MALIOC SAIDA [VAR=valor ...]
"""
import os, re, subprocess, sys, glob
bench, frame, malioc, out = sys.argv[1:5]
extra = dict(a.split('=', 1) for a in sys.argv[5:])
os.makedirs(out, exist_ok=True)
for f in glob.glob(os.path.join(out, '*')):
    if f.endswith(('.frag', '.vert', '.spv')):
        os.unlink(f)
env = dict(os.environ, NXGL_PIPESTATS='1', NIER_MALI_LIKE='1', NXGL_DUMP_DIR=out, NIER_BENCH_MODES='0', NIER_BENCH_SECONDS='2', **extra)
log = subprocess.run(['timeout', '120', bench, frame], env=env, capture_output=True, text=True).stderr
line = [l for l in log.splitlines() if '[nxgl-ps]' in l][-1]
rows = []
for pid, px, dr in re.findall(r'p(\d+)=(\d+)/([\d.]+)d', line):
    fr = [f for f in glob.glob(os.path.join(out, f'p{pid}_*.frag')) if not f.endswith('.raw.frag')]
    if not fr:
        continue
    spv = os.path.join(out, 't.spv')
    # teste de alfa: no jogo o modo vem por constante de especialização; aqui aproxima com 'maior que' (4)
    src = open(fr[0]).read().replace('layout(constant_id = 0) const int nx_af = 8;', 'const int nx_af = 4;')
    tmp = os.path.join(out, 't.frag'); open(tmp, 'w').write(src)
    subprocess.run(['glslangValidator', '-V', '-S', 'frag', tmp, '-o', spv], capture_output=True)
    o = subprocess.run([malioc, '-c', 'Mali-G31', '--vulkan', '--fragment', spv], capture_output=True, text=True).stdout
    t = re.search(r'Total instruction cycles:\s+([\d.]+)\s+([\d.]+)\s+([\d.]+)\s+([\d.]+)', o)
    a, tx = (float(t.group(1)), float(t.group(4))) if t else (0.0, 0.0)
    raw = [f for f in glob.glob(os.path.join(out, f'p{pid}_*.raw.frag'))]
    rows.append((int(px) * max(a, tx) / 1e6, pid, int(px), float(dr), a, tx, os.path.basename(raw[0]) if raw else '', 'late ZS update: true' in o))
rows.sort(reverse=True)
tot = sum(r[0] for r in rows)
print(f'total {tot:.2f} Mpx*ciclo')
for r in rows[:25]:
    print(f'{r[0]:6.2f} {100 * r[0] / tot:5.1f}%  p{r[1]:<4} px {r[2]:8d} desenhos {r[3]:5.1f}  A {r[4]:6.2f} T {r[5]:5.2f}  {r[6]} {"Z-tardio" if r[7] else ""}')
