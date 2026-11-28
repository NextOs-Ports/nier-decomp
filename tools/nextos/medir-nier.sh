#!/bin/sh
# Bateria de medida do banco de replay no Aquário (headless). Pausa o ES (o menu disputa a GPU) e fixa a GPU em
# 400 MHz (régua da casa); devolve os dois no fim, inclusive em erro. Uso: medir-nier.sh [ranking]
cd /storage/roms/ports/nier-vk || exit 1
D=/sys/class/devfreq/fe400000.gpu
ES=$(pidof emulationstation)
# ROM sem devfreq da GPU (ex.: r204 no .132): a GPU já fica fixa em 400 MHz
ORIG=$(cat $D/max_freq 2>/dev/null)
volta() { [ -n "$ES" ] && kill -CONT $ES; [ -n "$ORIG" ] && echo "$ORIG" > $D/max_freq; }
trap volta EXIT INT TERM
[ -n "$ORIG" ] && echo 400000000 > $D/max_freq
[ -n "$ES" ] && kill -STOP $ES
SH=NXGL_SHADER_OVERRIDE=/storage/roms/ports/nier-vk/shaders
med() { nome=$1; shift; ./run-vk.sh NIER_BENCH_SECONDS=${SEG:-5} "$@" 2>&1 | grep -E "nier-bench\] modo" | tail -1 | sed -E "s/.*quadros: ([0-9.]+) ms.*CPU do replay ([0-9.]+).*/\1 ms (CPU \2)/;s|^|$nome: |"; }
med "base (tudo ligado)" $SH
med "sem composição nova" X=1
med "sem descarte antecipado" $SH NXGL_NO_EARLY_KILL=1
med "teto: sem gama de textura" $SH NXGL_AB_NOGAMMA=1
med "base de novo" $SH
if [ "$1" = ranking ]; then
  mkdir -p dump; ./run-vk.sh NIER_BENCH_SECONDS=1 $SH NXGL_DUMP_DIR=/storage/roms/ports/nier-vk/dump > /dev/null 2>&1
  for p in $(ls dump | grep "\.frag$" | sed -E "s/^p([0-9]+)_.*/\1/" | sort -n | uniq); do SEG=3 med "sem programa $p" $SH NXGL_SKIP_PROG=$p; done
fi
