#!/bin/sh
# Diagnóstico do NieR Vulkan no Aquário SEM TV e SEM SOM (regra: experimento nunca na tela do dono).
# A ponte de tela roda inteira (dma-heap, cópia, cerca) mas não troca o plano (NXVK_HEADLESS=1).
# Roteiro de controle interno (NIER_INPUT_SCRIPT), teto de memória por cgroup e corte duro em ${SEGUNDOS:-290} s.
# Uso: lab-headless.sh ROTEIRO_ARQ SAIDA [VAR=valor ...]
dir=/storage/roms/ports/nier-vk
roteiro=$1 out=$2; shift 2
mkdir -p "$out/user" "$dir/cache"  # save novo por rodada: com save antigo o roteiro de jogo novo cai em outro menu (tela preta)
cd "$dir" || exit 1
export LD_LIBRARY_PATH="$dir:/usr/lib/nextos-vulkan-s4"
export VK_DRIVER_FILES=/usr/lib/nextos-vulkan-s4/icd.d/nextos-mali.json VK_ICD_FILENAMES=/usr/lib/nextos-vulkan-s4/icd.d/nextos-mali.json
export NIER_NATIVE_RENDER=1 NXGL_SPIRV_CACHE="$dir/spv" NXGL_SHADER_OVERRIDE="$dir/shaders" NXGL_PIPELINE_CACHE="$dir/cache/pipelines.bin" NXVK_HEADLESS=1 SDL_VIDEO_DRIVER=offscreen  # áudio real em silêncio (--audio_mute): sem saída de som o jogo fica preso no esmaecimento preto
export NIER_INPUT_SCRIPT="$(cat "$roteiro")"
for kv in "$@"; do export "$kv"; done
timeout -s TERM -k 5 "${SEGUNDOS:-290}" systemd-run --scope -q -p MemoryMax=${MEMMAX:-1300M} \
  ./nier --game_data_root="$dir/game" --user_data_root="$out/user" --cache_root="$dir/cache" --gpu_plugin=null \
  --headless --audio_mute=true --log_file="$out/runtime.log" --log_level=info > "$out/console.log" 2>&1
echo "status $?" > "$out/fim.txt"
