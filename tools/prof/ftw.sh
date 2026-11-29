#!/bin/sh
# ftw.sh SAIDA.gz SEGUNDOS: ftrace do escalonador (switch/waking) por N s; só leitura do sistema, devolve o buffer ao fim
T=/sys/kernel/debug/tracing; o=$1; s=${2:-4}
echo 0 > $T/tracing_on; echo 6000 > $T/buffer_size_kb; echo > $T/trace
echo 1 > $T/events/sched/sched_switch/enable; echo 1 > $T/events/sched/sched_waking/enable
echo 1 > $T/tracing_on; sleep $s; echo 0 > $T/tracing_on
echo 0 > $T/events/sched/sched_switch/enable; echo 0 > $T/events/sched/sched_waking/enable
gzip -1 -c $T/trace > $o; echo > $T/trace; echo 4 > $T/buffer_size_kb
