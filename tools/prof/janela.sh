#!/bin/sh
# janela.sh PROC IDADE SEGUNDOS SAIDA.gz: espera o processo PROC chegar a IDADE s de vida e grava ftrace de SEGUNDOS
p=; i=0; while [ -z "$p" ] && [ $i -lt 600 ]; do p=$(pgrep -x "$1" | head -1); sleep 0.5; i=$((i+1)); done
[ -n "$p" ] || { echo "sem processo $1"; exit 1; }
hz=$(getconf CLK_TCK 2>/dev/null || echo 100)
while :; do st=$(cut -d' ' -f22 /proc/$p/stat 2>/dev/null) || exit 1; up=$(cut -d' ' -f1 /proc/uptime)
  idade=$(awk -v u=$up -v s=$st -v h=$hz 'BEGIN{printf "%d", u-s/h}'); [ $idade -ge $2 ] && break; sleep 0.3; done
sh $(dirname $0)/ftw.sh $4 $3; echo "trace idade $2 s: $(ls -la $4)"
