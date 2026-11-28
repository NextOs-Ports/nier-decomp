#!/bin/sh
# NieR (Xbox 360) — LABORATÓRIO do renderizador Vulkan (nxgl) no Aquário (Mali-G31). Não é o lançador oficial:
# sai da lista do ES no fim de cada rodada de teste. SELECT+START fecha o jogo; o teto mata o processo exato.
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
export NIER_NATIVE_RENDER=1 NXGL_SPIRV_CACHE="$dir/spv" NXGL_SHADER_OVERRIDE="$dir/shaders" NXGL_PIPELINE_CACHE="$dir/cache/pipelines.bin"
[ -f "$dir/lab.env" ] && . "$dir/lab.env"   # variáveis do experimento (ex.: NIER_MUDO=1, NXGL_GPU_PROFILE=1)
unset SDL_AUDIODRIVER SDL_AUDIO_DRIVER AUDIODEV SDL_AUDIO_ALSA_DEFAULT_PLAYBACK_DEVICE SDL_VIDEODRIVER
# o ES exporta SDL_VIDEO_DRIVER=mali (o SDL3 estático do jogo não tem): sem janela SDL, a imagem vai pela ponte do nxgl
export SDL_VIDEO_DRIVER=offscreen
mudo=false; [ "${NIER_MUDO:-0}" = 1 ] && mudo=true  # silêncio pela saída real: sem saída de som o jogo trava no preto
# teto: carga + 5 min de jogo (regra da casa); o timeout manda SIGTERM ao processo do jogo e o nxgl devolve a tela
exec timeout -s TERM -k 5 "${NIER_TETO:-330}" ./nier --game_data_root="$dir/game" --user_data_root="$dir/user-data" \
  --cache_root="$dir/cache" --gpu_plugin=null --headless --audio_mute=$mudo --log_file="$dir/logs/runtime.log" --log_level=info \
  > "$dir/logs/console.log" 2>&1
