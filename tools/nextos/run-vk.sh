#!/bin/sh
# Banco de replay Vulkan no Aquário (headless, sem TV/som), teto de memória e 80 s. Uso: run-vk.sh [VAR=valor ...]
cd /storage/roms/ports/nier-vk
export LD_LIBRARY_PATH=/usr/lib/nextos-vulkan-s4 VK_DRIVER_FILES=/usr/lib/nextos-vulkan-s4/icd.d/nextos-mali.json VK_ICD_FILENAMES=/usr/lib/nextos-vulkan-s4/icd.d/nextos-mali.json NXGL_DISPLAY=0 NXGL_SPIRV_CACHE=/storage/roms/ports/nier-vk/spv NIER_BENCH_SECONDS=${NIER_BENCH_SECONDS:-6} NIER_BENCH_MODES=${NIER_BENCH_MODES:-0} NIER_BENCH_VAZAO=${NIER_BENCH_VAZAO:-1}
for kv in "$@"; do export "$kv"; done
exec timeout -k 5 80 env "$@" systemd-run --scope -q -p MemoryMax=900M ${BENCH:-./bench-vk} ${FRAME:-frame.bin}
