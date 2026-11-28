#!/bin/sh
# Resumo de uma rodada do lab-headless: qps na tela e travadinhas (>50 ms) por janela de 5 s, e ocupação da GPU.
# Uso: resumo-lab.sh PASTA_DA_RODADA
d=$1
echo "qps(travadinhas):"; grep "nxgl-tela\] [0-9]" "$d/console.log" | sed -E 's/.*\] ([0-9.]+) qps.*>50 ms: ([0-9]+).*/\1(\2)/' | tr '\n' ' '; echo
[ -f "$d/gpu.txt" ] && { echo "GPU ocupada %:"; awk 'NF>=5{b=$3;i=$5; if(n++){db=b-pb;di=i-pi; if(db+di>0) printf "%.0f ", 100*db/(db+di)} pb=b;pi=i}' "$d/gpu.txt"; echo; }
