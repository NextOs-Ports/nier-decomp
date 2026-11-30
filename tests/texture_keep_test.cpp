#include "../port/render/texture_keep.h"
#include <random>
using namespace nier::render;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "FALHOU linha %d: %s\n", __LINE__, #x); return 1; } } while (0)
int main() {
  std::vector<IdleTexture> v = {{1000, 10, 0}, {700, 10, 1}, {500, 10, 2}, {990, 10, 3}, {600, 10, 4}};
  CHECK((TexturesToDrop(v, 1000, 0) == std::vector<size_t>{2, 4, 1}));   // antigo: toda ociosa > 120 sai, a usada fica
  CHECK((TexturesToDrop(v, 1000, 20) == std::vector<size_t>{2}));        // sai só a mais antiga
  CHECK(TexturesToDrop(v, 1000, 30).empty());
  CHECK((TexturesToDrop({{1000, 10, 0}, {10000, 10, 1}}, 10001, 1000) == std::vector<size_t>{0}));  // mais de 9000 quadros
  CHECK(TexturesToDrop({{880, 10, 0}}, 1000, 0).empty() && TexturesToDrop({{879, 10, 0}}, 1000, 0).size() == 1);  // borda
  std::mt19937 r(7);
  for (int k = 0; k < 20000; ++k) {  // modelo direto: nunca apaga usada; o que fica de ocioso cabe no orçamento
    std::vector<IdleTexture> t; uint64_t frame = 20000, budget = 1 + r() % 400;
    for (size_t i = 0, n = r() % 40; i < n; ++i) t.push_back({frame - r() % 12000, uint32_t(r() % 60), i});
    auto d = TexturesToDrop(t, frame, budget);
    std::vector<bool> out(t.size()); for (auto i : d) { CHECK(!out[i]); out[i] = true; CHECK(frame - t[i].lastUsed > 120); }
    uint64_t left = 0, newestOut = 0, oldestIn = ~0ull;
    for (auto& e : t) if (frame - e.lastUsed > 120) { if (out[e.index]) newestOut = std::max(newestOut, e.lastUsed); else { left += e.bytes; oldestIn = std::min(oldestIn, e.lastUsed); CHECK(frame - e.lastUsed <= 9000); } }
    CHECK(left <= budget && newestOut <= oldestIn);
  }
  std::puts("texture_keep OK");
}
