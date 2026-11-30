#!/bin/bash
# RECEITA ÚNICA do executável do NieR para o Aquário (regra do dono, 29/11/2026): toda build ARM sai DAQUI.
# Nada vem de cache de outra pasta: compilador, PGO, perfil, SDK, tradutor e reconstruções aprovadas estão escritos
# abaixo. No fim o script CONFERE o binário e falha se faltar algo (PGO, ThinLTO, função aprovada fora do binário).
#
# Uso (da raiz do repositório):  tools/nextos/build-nier.sh [pasta_de_build=arm-pgo]
#   PERFIL=<arquivo .profdata>   troca o perfil de PGO (padrão: vila1h; perfil novo = nome novo de arquivo)
#   SEM_PGO=1                    build instrumentada/sem PGO só para coletar perfil (o script avisa em voz alta)
#   GERA_PGO=1                   build instrumentada (perfil com NIER_PGO_DUMP_S e LLVM_PROFILE_FILE)
#   RODADAS="a.json;b.json"      rodadas do nierverify a somar (padrão: todas as evidence/verify/r300-*.json)
set -euo pipefail
cd "$(git rev-parse --show-toplevel)"
B=${1:-arm-pgo}
TC=/home/felipe/NextOS-Elite-Edition/build.NextOS-Retro-Elite-Edition-Amlogic-nx.aarch64-5/toolchain
export NEXTOS_TOOLCHAIN=$TC
SR=$TC/aarch64-libreelec-linux-gnu/sysroot
SDK=/mnt/ARQUIVOS/HOME-FELIPE/ports_compile/nier-build/x1/sdk-arm64
SDKSRC=/mnt/ARQUIVOS/HOME-FELIPE/ports_compile/nier-build/x1/rt-1h/src  # fonte do runtime com os patches de tools/recomp/sdk (rebuild: tools/recomp/build_runtime_1h.sh)
HOSTSDK="/mnt/ARQUIVOS/TRABALHO CLAUDE CODE/03-PORTS-E-RECEITAS/projetos/RAYMAN-ORIGINS-NEXTOS-GL-20261002/work-state/sdk/linux-amd64"
PERFIL=${PERFIL:-/mnt/ARQUIVOS/HOME-FELIPE/ports_compile/nier-build/pgo/vila1h.profdata}
DATA=/mnt/ARQUIVOS/HOME-FELIPE/ports_compile/nier-data
# ORDEM=<lista>  ordem das funções na ligação (padrão: tools/nextos/nier-order.txt); ORDEM= (vazio) desliga
ORDEM=${ORDEM-$PWD/tools/nextos/nier-order.txt}
falha(){ echo "build-nier: ERRO: $*" >&2; exit 1; }

for p in "$TC/bin/clang++" "$SDK/lib/cmake/rexglue" "$HOSTSDK/bin/rexglue" "$DATA/deps/dmc3-xenos-c76b074-nier" \
         $SDKSRC/out/linux-arm64/librexruntime.so; do
  [ -e "$p" ] || falha "dependência ausente: $p"
done
# Biblioteca da zona JIT (LD_PRELOAD do lançador). SO_JIT=1 compila só ela.
$TC/bin/aarch64-libreelec-linux-gnu-gcc -O2 -mcpu=cortex-a35 -Wall -Werror -shared -fPIC -s -o libnier-jit.so tools/nextos/nier_jit.c -ldl || falha "libnier-jit.so"
$TC/bin/llvm-nm -D --defined-only libnier-jit.so | grep -qw ioctl || falha "libnier-jit.so sem ioctl"
[ -z "${SO_JIT:-}" ] || { echo "build-nier: OK libnier-jit.so sha256 $(sha256sum libnier-jit.so | cut -c1-16)"; exit 0; }
[ -e port/game ] || ln -s "$DATA/game" port/game
# A configuração do CMake exige o código gerado; a própria build regenera por cima (ReXGlue + funclet_r12).
if [ ! -d port/generated/default ]; then
  src=$(ls -d /mnt/ARQUIVOS/HOME-FELIPE/ports_compile/nier-*/port/generated 2>/dev/null | grep -v "^$PWD/" | head -1)
  [ -n "$src" ] || falha "sem port/generated para semear a configuração"
  cp -a "$src" port/generated
fi

if [ -n "${GERA_PGO:-}" ]; then SEM_PGO=1; pgo=(-DNIER_PGO=generate -DNIER_PGO_PROFILE= "-DNIER_PGO_RUNTIME=${PGO_RT:-/mnt/ARQUIVOS/IA/CLAUDE/projetos/tomb-raider-legend/deps-aarch64/libclang_rt.profile-aarch64.llvm22.a}"); echo "build-nier: instrumentada";
elif [ -n "${SEM_PGO:-}" ]; then pgo=(-DNIER_PGO= -DNIER_PGO_PROFILE=); echo "build-nier: ATENÇÃO: SEM PGO (só para coleta)";
else [ -f "$PERFIL" ] || falha "perfil de PGO não existe: $PERFIL"; pgo=(-DNIER_PGO=use "-DNIER_PGO_PROFILE=$PERFIL"); fi
if [ -z "${RODADAS+x}" ]; then shopt -s nullglob; r=("$PWD"/evidence/verify/r300-*.json); shopt -u nullglob; RODADAS=$(IFS=';'; echo "${r[*]}"); fi

cmake -S port -B "$B" -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE="$PWD/port/cmake/aarch64.cmake" -DCMAKE_CXX_COMPILER=$TC/bin/clang++ -DCMAKE_C_COMPILER=$TC/bin/clang \
  -DCMAKE_CXX_FLAGS="-mcpu=cortex-a35 -gline-tables-only" -DCMAKE_EXE_LINKER_FLAGS=-fuse-ld=lld -DCMAKE_LINKER_TYPE=LLD \
  -DCMAKE_PREFIX_PATH=$SDK -Drexglue_DIR=$SDK/lib/cmake/rexglue -Dfmt_DIR=$SDK/lib/cmake/fmt -Dspdlog_DIR=$SDK/lib/cmake/spdlog \
  -Dutf8cpp_DIR=$SDK/share/utf8cpp/cmake -DVulkanHeaders_DIR=$SDK/share/cmake/VulkanHeaders \
  -DVulkanMemoryAllocator_DIR=$SDK/share/cmake/VulkanMemoryAllocator \
  -DREXGLUE_HOST_TOOL="$HOSTSDK/bin/rexglue" -DREXGLUE_PLUGIN_SOURCE=$SDKSRC \
  -DREXGLUE_RECOMP_DEBUG_INFO=line-tables-only \
  -DNIER_RUNTIME_LIBRARY=$SDKSRC/out/linux-arm64/librexruntime.so \
  -DNIER_RENDER_GLES2=ON -DNIER_RENDER_VULKAN=ON -DNIER_THINLTO=ON -DNIER_DECOMP_OVERRIDES=ON \
  "-DNIER_ORDER_FILE=$ORDEM" -DNIER_DECOMP_OVERRIDES_LIST= -DNIER_DECOMP_EXCLUDE= "-DNIER_DECOMP_RUNS=$RODADAS" "${pgo[@]}" \
  -DNIER_BUILD_LIFECYCLE_PROBE=OFF -DNIER_BUILD_SERVICE_PROBE=OFF \
  -DNIER_XENOS_TRANSLATOR_DIR=$DATA/deps/dmc3-xenos-c76b074-nier -DNIER_XENOS_TRANSLATOR_PATCHED=ON \
  -DNIER_VULKAN=$SR/usr/lib/libvulkan.so -DNIER_DRM=$SR/usr/lib/libdrm.so -DNIER_DRM_INCLUDE=$SR/usr/include \
  -DNIER_VMA_INCLUDE=$SDK/include -DNIER_LLVM_NM=$TC/bin/llvm-nm \
  $(for l in glslang SPIRV MachineIndependent GenericCodeGen OGLCompiler OSDependent; do echo "-DNIER_GLSLANG_$l=$SDK/lib/lib$l.a"; done) \
  > "$B.config.log" 2>&1 || { tail -30 "$B.config.log"; falha "configuração do CMake"; }
PATH=$TC/bin:$PATH nice -n 10 ninja -C "$B" nier rexgpu-null

# Conferência: o que está ligado neste binário
c(){ grep -E "^$1:" "$B/CMakeCache.txt" | cut -d= -f2-; }
[ -n "${SEM_PGO:-}" ] || { [ "$(c NIER_PGO)" = use ] && [ "$(c NIER_PGO_PROFILE)" = "$PERFIL" ] || falha "PGO não ficou ligado"; }
[ "$(c NIER_THINLTO)" = ON ] || falha "ThinLTO desligado"
python3 - "$RODADAS" "$B" <<'PY' || falha "função aprovada no nierverify ficou fora do binário"
import json,sys
want=set()
for r in filter(None,sys.argv[1].split(';')):
    for x in json.load(open(r))['results']:
        if x['pass'] and x.get('time_pass',True): want.add(x['name'])
b=sys.argv[2]
have=set(l.strip() for l in open(b+'/nier_decomp_overrides.txt'))|{l.strip().replace('nier_native_','') for l in open(b+'/nier_decomp_overrides.backends.txt')}
miss=sorted(want-have); print(f'build-nier: reconstruções no binário: {len(have)}; aprovadas nas rodadas: {len(want)}, fora: {len(miss)} {miss[:8]}')
sys.exit(1 if miss else 0)
PY
echo "build-nier: OK $B/nier sha256 $(sha256sum "$B/nier" | cut -c1-16) | PGO $( [ -n "${SEM_PGO:-}" ] && echo NÃO || basename "$PERFIL") | ThinLTO | commit $(git rev-parse --short HEAD)$(git diff --quiet || echo '+mudanças')"
