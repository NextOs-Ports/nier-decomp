#!/bin/bash
# Gera no PC os .spv que o jogo compilaria na 1ª aparição de cada programa, com a MESMA chave (nome) e os mesmos bytes.
# Uso: tools/nextos/gerar-spv.sh <gerador> <nomes-do-aparelho.txt> <saída nova> quadro.bin...
#   gerador  = nier_spv_corpus de PC construído do commit final (alvo do port/render/CMakeLists.txt)
#   nomes    = um <chave>.spv por linha: o que já está em spv/ no aparelho (vazio = tudo é novo)
# Saída: pacote/ (só o que o aparelho ainda não tem) e recibo.txt. Os .spv derivam dos shaders do jogo: NUNCA no git.
# Só os SPIR-V: o pipeline da Mali é compilado no aparelho, no 1º uso, e o PC não consegue gerá-lo.
set -euo pipefail
[ $# -ge 4 ] || { sed -n 2,7p "$0"; exit 2; }
R=$(cd "$(dirname "$0")/../.." && pwd); G=$(realpath "$1"); N=$(realpath "$2"); O=$3; shift 3
[ -e "$O" ] && { echo "ERRO: $O já existe (use pasta nova)"; exit 2; }
mkdir -p "$O/tudo" "$O/pacote" "$O/log"; O=$(realpath "$O")
[ -z "$(git -C "$R" status --porcelain -- port src)" ] || { echo "ERRO: árvore com mudanças: o pacote não corresponde a um commit"; exit 2; }
# O recibo cita o commit desta árvore: só vale para um gerador construído aqui (CONTROLE=1 aceita outro, p/ comparar).
case "$G" in "$R"/*) ;; *) [ -n "${CONTROLE:-}" ] || { echo "ERRO: gerador fora desta árvore ($G)"; exit 2; };; esac
sort -u "$N" > "$O/aparelho.txt"; k=0
for q in "$@"; do
  k=$((k+1)); d="$O/log/q$k"; mkdir "$d"
  # O ambiente é o do lançador (tools/nextos/NieR.sh) no que muda o texto do shader. Nada de janela: sem DISPLAY.
  env -i PATH=/usr/bin HOME=/tmp EGL_PLATFORM=surfaceless VK_DRIVER_FILES=/usr/share/vulkan/icd.d/lvp_icd.json \
    VK_ICD_FILENAMES=/usr/share/vulkan/icd.d/lvp_icd.json NXGL_SPIRV_CACHE="$d" NXGL_SHADER_OVERRIDE="$R/port/render/vk/shaders" \
    NIER_NO_FOG=1 NIER_SHADOW=1 NIER_SHADOW_MASK_SCALE=0.75 NIER_SHADOW_RATE=1 NIER_RENDER_AHEAD=1 NIER_NATIVE_RENDER=1 \
    NIER_PROGRAM_BUDGET=0 NIER_MATERIAL_AUDIT=1 timeout 120 nice -n 10 "$G" "$q" > "$O/log/q$k.out" 2> "$O/log/q$k.err" \
    || { echo "ERRO: $q (rc=$?)"; tail -2 "$O/log/q$k.err"; exit 1; }
  ! grep -q "não compilou\|falhou" "$O/log/q$k.err" || { echo "ERRO: shader recusado em $q"; exit 1; }
  for f in "$d"/*.spv; do
    b=$(basename "$f"); [[ $b =~ ^[0-9a-f]{16}\.spv$ ]] || { echo "ERRO: nome $b"; exit 1; }
    if [ -e "$O/tudo/$b" ]; then cmp -s "$f" "$O/tudo/$b" || { echo "ERRO: $b com dois conteúdos"; exit 1; }; else cp "$f" "$O/tudo/$b"; fi
  done
done
for f in "$O"/tudo/*.spv; do spirv-val --target-env vulkan1.1 "$f" || { echo "ERRO: inválido $f"; exit 1; }; done
ls "$O/tudo" | comm -23 - "$O/aparelho.txt" > "$O/novos.txt"
while read -r b; do cp "$O/tudo/$b" "$O/pacote/$b"; done < "$O/novos.txt"
{ echo "commit $(git -C "$R" rev-parse HEAD)${CONTROLE:+ (CONTROLE: o gerador é de outra árvore)}"; echo "gerador sha256 $(sha256sum "$G" | cut -d' ' -f1)"; echo "quadros $k"
  echo "gerados $(ls "$O/tudo" | wc -l)"; echo "já no aparelho $(ls "$O/tudo" | comm -12 - "$O/aparelho.txt" | wc -l)"; echo "novos (pacote) $(wc -l < "$O/novos.txt"), $(du -cb "$O"/pacote/*.spv 2>/dev/null | tail -1 | cut -f1) bytes"
  (cd "$O/pacote"; for f in *.spv; do if [ -e "$f" ]; then sha256sum "$f"; fi; done); } > "$O/recibo.txt"
sed -n 1,6p "$O/recibo.txt"
