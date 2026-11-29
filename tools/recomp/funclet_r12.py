#!/usr/bin/env python3
"""Pós-geração: com non_argument_as_local, r12 vira variável local, mas os funclets
(finally/catch) recebem nele o quadro do dono, inclusive na saída normal do bloco.
Quem chama publica r12 em ctx e o funclet começa por ele. Idempotente."""
import re, sys
from pathlib import Path
root = Path(sys.argv[1])
FN = re.compile(r'^DEFINE_REX_FUNC\((\w+)\) \{\n.*?^\}', re.S | re.M)
files = {p: p.read_text() for p in sorted(root.glob('nier_recomp.*.cpp'))}
funclets = set()
for text in files.values():
    for m in FN.finditer(text):
        head = m[0].split('\n')
        body = [l for l in head if l.startswith('\t') and not l.startswith('\t//')]
        for l in body:
            if re.search(r'\br12\.\w+ = ', l) or 'PPCRegister r12' in l and False: break
            if re.search(r'r31\.s64 = r12\.s64 \+ -?\d+;', l): funclets.add(m[1]); break
calls = 0
call = re.compile(r'^(\t+)(' + '|'.join(sorted(funclets)) + r')\(ctx, base\);', re.M) if funclets else None
for p, text in files.items():
    def fix(m):
        global calls
        s = m[0]
        if m[1] in funclets: s = s.replace('\tPPCRegister r12{};', '\tPPCRegister r12 = ctx.r12;', 1)
        if '\tPPCRegister r12' in s:
            def c(k):
                global calls
                calls += 1
                return f'{k[1]}ctx.r12 = r12;\n{k[0]}'
            s = call.sub(c, s.replace('ctx.r12 = r12;\n', '').replace('\t\n', '\n')) if 'ctx.r12 = r12;\n' not in s else s
        return s
    new = FN.sub(fix, text) if call else text
    if new != text: p.write_text(new)
print(f'funclet_r12: {len(funclets)} funclets, {calls} chamadas ajustadas')
