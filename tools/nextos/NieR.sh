#!/bin/sh
# NieR (Xbox 360) — lançador do Aquário (Mali-G31, renderizador Vulkan nxgl). SELECT+START fecha o jogo e devolve a
# tela do menu. Arquivos em /storage/roms/ports/nier-vk (jogo em game/, executável, bibliotecas, shaders, caches).
dir=/storage/roms/ports/nier-vk
cd "$dir" || exit 1
mkdir -p user-data cache logs
case "$(cat /sys/class/misc/mali0/device/gpuinfo 2>/dev/null)" in
  *Mali-G*) ;;
  *) echo 'NieR (Vulkan) requer a Mali-G do Aquário.' > logs/console.log; exit 1 ;;
esac
export LD_LIBRARY_PATH="$dir:/usr/lib/nextos-vulkan-s4"
export VK_DRIVER_FILES=/usr/lib/nextos-vulkan-s4/icd.d/nextos-mali.json
export VK_ICD_FILENAMES="$VK_DRIVER_FILES"
# O PulseAudio guarda o volume do NieR separado dos demais ports ReXGlue.
export PULSE_PROP="${PULSE_PROP:+$PULSE_PROP }module-stream-restore.id=sink-input-by-application-id:nier-x360-estereo"
export NIER_AUDIO_PACKET_US=5000 NIER_AUDIO_MIX_NICE=-10
export NIER_RING_BACKOFF=1 NIER_PRESENT_MAX_VBLANKS=2
export NIER_NO_FOG="${NIER_NO_FOG:-1}"
# Sombras: desligadas por padrão (FPS). SELECT+R1 no jogo liga ou desliga e grava a escolha em sombras.on.
export NIER_SHADOW_MASK_SCALE=0.75
unset NIER_SHADOW; [ -f "$dir/sombras.on" ] && export NIER_SHADOW=1
export NIER_NATIVE_RENDER=1 NXGL_SPIRV_CACHE="$dir/spv" NXGL_SHADER_OVERRIDE="$dir/shaders" NXGL_PIPELINE_CACHE="$dir/cache/pipelines.bin"
unset SDL_AUDIODRIVER SDL_AUDIO_DRIVER AUDIODEV SDL_AUDIO_ALSA_DEFAULT_PLAYBACK_DEVICE SDL_VIDEODRIVER NIER_INPUT_SCRIPT
# o ES exporta SDL_VIDEO_DRIVER=mali (o SDL3 estático do jogo não tem): sem janela SDL, a imagem vai pela ponte do nxgl
export SDL_VIDEO_DRIVER=offscreen
# FPS (29/11): sem montar os pacotes de GPU originais; leves e urgentes (áudio, Main) na frente, depois a lógica e o desenho.
export NIER_BYPASS_PM4=1 NIER_GAME_NICE=-10 NIER_DRAW_NICE=-6 NIER_LIGHT_NICE=-16 NIER_AUDIO_MIX_NICE=-12 NIER_RENDER_AHEAD=1 NXGL_BUFFERS=4
# Movimento: passo de tempo suave (a soma continua o tempo real) e sombra em todo quadro (a máscara é de tela: alternada, tremia no personagem).
export NIER_DT_SMOOTH=1 NIER_SHADOW_RATE=1
# Som: estéreo em float com o dobro do volume e limitador (audio_gain.c), só no processo do jogo.
export NIER_AUDIO_GAIN=2
audio="$dir/libnier-audio.so"; [ -f "$audio" ] || audio=
[ -f "$dir/diag.env" ] && . "$dir/diag.env"  # diagnóstico opcional (captura de tela); ausente no uso normal
# Governador "performance" só durante o jogo: o schedutil roda em tempo real e tomava a vez da lógica. O valor lido na
# entrada volta em qualquer saída (fim normal, erro ou sinal do menu).
gov=/sys/devices/system/cpu/cpu0/cpufreq/scaling_governor
old=$(cat "$gov" 2>/dev/null)
# Agendador: migração e preempção mais rápidas durante o jogo (a lógica esperava vaga 19 % do tempo; ficou em 11 %).
sd=/sys/kernel/debug/sched
m0=$(cat $sd/migration_cost_ns 2>/dev/null); w0=$(cat $sd/wakeup_granularity_ns 2>/dev/null); g0=$(cat $sd/min_granularity_ns 2>/dev/null)
volta() {
  [ -n "$old" ] && echo "$old" > "$gov" 2>/dev/null
  [ -n "$m0" ] && echo "$m0" > $sd/migration_cost_ns 2>/dev/null
  [ -n "$w0" ] && echo "$w0" > $sd/wakeup_granularity_ns 2>/dev/null
  [ -n "$g0" ] && echo "$g0" > $sd/min_granularity_ns 2>/dev/null
}
trap 'volta' EXIT
trap '[ -n "$pid" ] && kill -TERM "$pid" 2>/dev/null; wait "$pid"; exit 143' TERM INT HUP
[ -n "$old" ] && echo performance > "$gov" 2>/dev/null
[ -n "$m0" ] && echo 0 > $sd/migration_cost_ns 2>/dev/null
[ -n "$w0" ] && echo 500000 > $sd/wakeup_granularity_ns 2>/dev/null
[ -n "$g0" ] && echo 750000 > $sd/min_granularity_ns 2>/dev/null
LD_PRELOAD="${LD_PRELOAD:+$LD_PRELOAD${audio:+:}}$audio" ./nier --game_data_root="$dir/game" --user_data_root="$dir/user-data" --cache_root="$dir/cache" --gpu_plugin=null \
  --headless --log_file="$dir/logs/runtime.log" --log_level=info > "$dir/logs/console.log" 2>&1 &
pid=$!
wait "$pid"
rc=$?
exit "$rc"
