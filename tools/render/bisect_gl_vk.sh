#!/bin/sh
# Bisseção GL x Vulkan (nxgl) no banco de replay: mesma imagem até N desenhos? Uso: bisect_gl_vk.sh GLBENCH VKBENCH FRAME.bin OUT N...
gl=$1 vk=$2 frame=$3 out=$4; shift 4
mkdir -p "$out"
for n in "$@"; do
  NIER_REPLAY_MAX_DRAWS=$n NIER_BENCH_MODES=0 NIER_BENCH_SECONDS=0.2 NIER_BENCH_PPM="$out/gl-$n.ppm" timeout 120 "$gl" "$frame" >/dev/null 2>&1
  NXGL_DEVICE=${NXGL_DEVICE:-1} NIER_REPLAY_MAX_DRAWS=$n NIER_BENCH_MODES=0 NIER_BENCH_SECONDS=0.2 NIER_BENCH_PPM="$out/vk-$n.ppm" timeout 120 "$vk" "$frame" >/dev/null 2>&1
  d=$(magick compare -metric AE -fuzz 6% "$out/gl-$n.ppm" "$out/vk-$n.ppm" null: 2>&1)
  echo "desenhos $n: pixels diferentes $d"
done
