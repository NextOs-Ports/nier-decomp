// Quais texturas do jogo sem uso podem ficar na memória. Antes, toda textura sem uso há 120 quadros (4 s) era apagada:
// virar a câmera e voltar decodificava tudo outra vez (479 descartes, 5.576 texturas, na partida de 40 min do dono).
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace nier::render {

struct IdleTexture { uint64_t lastUsed; uint32_t bytes; size_t index; };

// Índices a apagar: só entre as ociosas há mais de 120 quadros, da mais antiga para a mais nova, até o total ocioso caber
// em `budget`. Orçamento 0 = comportamento antigo. Ociosa há mais de 5 minutos sai sempre.
inline std::vector<size_t> TexturesToDrop(std::vector<IdleTexture> idle, uint64_t frame, uint64_t budget) {
  std::vector<size_t> drop;
  idle.erase(std::remove_if(idle.begin(), idle.end(), [&](const IdleTexture& t) { return frame - t.lastUsed <= 120; }), idle.end());
  uint64_t total = 0;
  for (const auto& t : idle) total += t.bytes;
  std::sort(idle.begin(), idle.end(), [](const IdleTexture& a, const IdleTexture& b) {
    return a.lastUsed != b.lastUsed ? a.lastUsed < b.lastUsed : a.index < b.index; });
  for (const auto& t : idle) {
    if (budget && total <= budget && frame - t.lastUsed <= 9000) break;
    drop.push_back(t.index);
    total -= t.bytes;
  }
  return drop;
}

// Sem folga de memória a retenção se desliga sozinha: ler do swap custa mais que decodificar.
inline uint64_t IdleTextureBudget() {
  static const uint64_t keep = [] { const char* v = std::getenv("NIER_TEX_KEEP_MB"); return uint64_t(v ? std::max(0, std::atoi(v)) : 48) << 20; }();
  static const uint64_t floor = [] { const char* v = std::getenv("NIER_TEX_KEEP_FREE_MB"); return uint64_t(v ? std::max(0, std::atoi(v)) : 200) << 10; }();
  if (!keep) return 0;
  uint64_t available = 0;
  if (FILE* f = std::fopen("/proc/meminfo", "r")) {
    char line[128];
    while (std::fgets(line, sizeof line, f)) { unsigned long long kb; if (std::sscanf(line, "MemAvailable: %llu", &kb) == 1) { available = kb; break; } }
    std::fclose(f);
  }
  return available >= floor ? keep : 0;
}

}  // namespace nier::render
