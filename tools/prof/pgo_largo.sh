#!/bin/bash
# pgo_largo.sh NOME TAG [RUNTIME]: PGO que cobre a vila E o prólogo (cidade, neve, 1º combate), pela régua com trava.
# Rodar da raiz do worktree. Passos:
#   1. build instrumentada em arm-gen-<TAG> (mesma configuração do mk.sh, NIER_PGO=generate);
#   2. rota da vila (105 s) e rota do prólogo (290 s) no .132 sem tela e sem som, cada uma grava um .profraw;
#   3. junta os dois perfis com peso igual num arquivo de NOME NOVO (nier-build/pgo/largo-<TAG>.profdata);
#   4. build de uso em arm-pgo-<TAG>.
# Depois: A/B na vila (2 × 2) contra o binário do perfil anterior, e o mesmo na ROTA=prologo.
# RUNTIME padrão: libclang_rt.profile do LLVM 22 (o toolchain do NextOS não traz o runtime de perfil).
set -eu
NOME=$1; TAG=$2; RT=${3:-/mnt/ARQUIVOS/IA/CLAUDE/projetos/tomb-raider-legend/deps-aarch64/libclang_rt.profile-aarch64.llvm22.a}
E=/mnt/ARQUIVOS/HOME-FELIPE/ports_compile/nier-team/e30; R=/storage/roms/ports/.transfer/nier-e30
P=/mnt/ARQUIVOS/HOME-FELIPE/ports_compile/nier-build/pgo; OUT=$P/largo-$TAG.profdata
TC=/home/felipe/NextOS-Elite-Edition/build.NextOS-Retro-Elite-Edition-Amlogic-nx.aarch64-5/toolchain
[ -e "$OUT" ] && { echo "$OUT já existe: use outro TAG (perfil novo sempre com nome novo)"; exit 2; }
$E/mk.sh arm-gen-$TAG -DNIER_PGO=generate -DNIER_PGO_RUNTIME=$RT -DNIER_PGO_PROFILE= > arm-gen-$TAG.log 2>&1
$E/lab $NOME pgv-$TAG arm-gen-$TAG/nier NIER_PGO_DUMP_S=100 LLVM_PROFILE_FILE=$R/runs/$NOME-pgv-$TAG/vila.profraw
ROTA=prologo $E/lab $NOME pgp-$TAG arm-gen-$TAG/nier NIER_PGO_DUMP_S=280 LLVM_PROFILE_FILE=$R/runs/$NOME-pgp-$TAG/prologo.profraw
T=$(mktemp -d -p /mnt/ARQUIVOS/IA/CLAUDE/temporarios pgo-$TAG.XXXX)
scp -q root@192.168.31.132:$R/runs/$NOME-pgv-$TAG/vila.profraw $T/ && scp -q root@192.168.31.132:$R/runs/$NOME-pgp-$TAG/prologo.profraw $T/
$TC/bin/llvm-profdata merge -weighted-input=1,$T/vila.profraw -weighted-input=1,$T/prologo.profraw -o "$OUT"
$TC/bin/llvm-profdata show "$OUT" | head -5
$E/mk.sh arm-pgo-$TAG -DNIER_PGO=use -DNIER_PGO_PROFILE="$OUT" > arm-pgo-$TAG.log 2>&1
echo "pronto: arm-pgo-$TAG/nier com $OUT; agora A/B vila e prólogo contra o perfil anterior"
