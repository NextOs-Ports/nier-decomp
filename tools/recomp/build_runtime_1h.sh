set -e
export NEXTOS_TOOLCHAIN=/home/felipe/NextOS-Elite-Edition/build.NextOS-Retro-Elite-Edition-Amlogic-nx.aarch64-5/toolchain
P=$(git rev-parse --show-toplevel); TC=$NEXTOS_TOOLCHAIN; cd ${SDKSRC_DIR:-/mnt/ARQUIVOS/HOME-FELIPE/ports_compile/nier-build/x1/rt-1h}
PATH=$TC/bin:$PATH cmake -S src -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=$P/port/cmake/aarch64.cmake \
 -DCMAKE_CXX_COMPILER=$TC/bin/clang++ -DCMAKE_C_COMPILER=$TC/bin/clang -DCMAKE_CXX_FLAGS="-mcpu=cortex-a35" -DCMAKE_C_FLAGS="-mcpu=cortex-a35" \
 -DREXGLUE_ENABLE_TRACY=OFF -DREXGLUE_ENABLE_PERF_COUNTERS=ON -DREXGLUE_BUILD_TESTS=OFF -DREXGLUE_ENABLE_FIDELITYFX=OFF -DREXGLUE_USE_SYSTEM_SDL3=ON -DREXGLUE_LINUX_DESKTOP_WSI=OFF
PATH=$TC/bin:$PATH ninja -C build rexruntime
