#!/bin/sh
# tpmu.sh (EXTRA da régua): acha a thread guest mais pesada do nier-* e conta a PMU dela por 8 s, em 2 grupos de eventos.
p=$(pgrep -f "nier-vk/nier" | head -1); best=0; tid=
for t in /proc/$p/task/*; do n=$(cat $t/comm); case "$n" in XThread*) u=$(cut -d' ' -f14 $t/stat); [ "$u" -gt "$best" ] && { best=$u; tid=${t##*/}; };; esac; done
echo "pid $p lógica $tid ($(cat /proc/$p/task/$tid/comm)) utime $best"
d=$(dirname $0); $d/turbo/pmu $tid 4 11 08 01 14 02 05; $d/turbo/pmu $tid 4 11 03 04 16 17 10
