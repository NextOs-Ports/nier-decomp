#!/bin/bash
# pc_vila.sh BIN SAIDA [VAR=valor ...]: rota da vila do lab no PC, sem tela (DISPLAY vazio, SDL offscreen, gpu null),
# save do dono COPIADO para SAIDA/user, corte duro de 105 s. PERF=1 grava perf de 66 a 99 s (jogo filho do perf: sem ptrace).
set -u
b=$(realpath "$1"); o=$(realpath -m "$2"); shift 2
G=/mnt/ARQUIVOS/HOME-FELIPE/ports_compile/nier-data/game; SAVE=/mnt/ARQUIVOS/HOME-FELIPE/ports_compile/nier-build/save-dono-20261129/s.tar
[ -e "$o" ] && { echo "saída $o já existe"; exit 2; }
mkdir -p "$o/user" "$o/cache"; tar -xf "$SAVE" -C "$o/user" --strip-components=1
unset DISPLAY WAYLAND_DISPLAY; export SDL_VIDEODRIVER=offscreen SDL_VIDEO_DRIVER=offscreen SDL_AUDIODRIVER=dummy NXVK_HEADLESS=1
export NIER_SHADOW=1 NIER_SHADOW_MASK_SCALE=0.75 NIER_NATIVE_RENDER=1 NIER_NO_FOG=1 NIER_BYPASS_PM4=1 NIER_DT_SMOOTH=1 NIER_SHADOW_RATE=1
export NIER_INPUT_SCRIPT='5s:start,10s:start,15s:start,20s:start,24s:a,28s:a,32s:a,36s:a,40s:a,44s:a,48s:a,52s:a,75s:walkdown:2300ms,80s:walkright:650ms,85s:lookright:2900ms,90s:x'
export NIER_FRAME_TIMES="$o/frames.csv"
for kv in "$@"; do export "$kv"; done
cd "$(dirname "$b")"
pre=(); [ "${PERF:-0}" = 1 ] && pre=(perf record -e cycles:u -F 499 -g --user-callchains -D 66000 -o "$o/perf.data" --)
timeout -s TERM -k 5 110 "${pre[@]}" timeout -s TERM -k 3 99 "$b" --game_data_root="$G" --user_data_root="$o/user" --cache_root="$o/cache" --gpu_plugin=null --headless --audio_mute=true --log_file="$o/runtime.log" --log_level=info > "$o/console.log" 2> "$o/stderr.log" &
p=$!
wait $p; echo "status $? quadros $(wc -l < "$o/frames.csv" 2>/dev/null)"
