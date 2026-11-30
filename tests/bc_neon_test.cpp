// Blocos DXT1/3/5 em NEON contra o decodificador escalar, byte a byte, e a imagem inteira (argumento "hash": imprime um
// hash de DecodeLevelAt em vários tamanhos/formatos/endians para comparar NIER_TEXTURE_BLOCK_FAST=0 com o padrão;
// "tempo": ns por bloco e ms por textura 512x512).
#include "../port/render/xenos_texture.h"
#include <chrono>
#include <cstdio>
#include <random>
#include <string>
using namespace nier::xenos;
static std::vector<uint8_t> g_mem;
static const uint8_t* Read(uint32_t a, uint32_t n) { return size_t(a) + n <= g_mem.size() ? g_mem.data() + a : nullptr; }
int main(int argc, char** argv) {
  std::mt19937_64 rng(1234);
  const std::string mode = argc > 1 ? argv[1] : "";
  if (mode == "hash") {
    g_mem.resize(32u << 20); for (auto& b : g_mem) b = uint8_t(rng());
    for (uint32_t f : {kDXT1, kDXT3, kDXT5}) for (uint32_t w : {4u, 13u, 64u, 300u, 512u}) for (uint32_t h : {4u, 30u, 256u, 512u})
      for (uint32_t en = 0; en < 4; ++en) for (bool tiled : {false, true}) for (uint32_t sw : {0x688u, 0x60Au}) {
        TextureFetch t{}; t.format = f; t.width = w; t.height = h; t.endian = en; t.tiled = tiled; t.dimension = 1; t.swizzle = sw; t.base = 4096;
        t.pitch = (w + 31) & ~31u;
        std::vector<uint8_t> out; const bool ok = DecodeLevel0(Read, t, out);
        uint64_t x = ok; for (uint8_t b : out) x = (x ^ b) * 0x100000001b3ull;
        std::printf("%u %ux%u e%u t%d s%X %016llx\n", f, w, h, en, int(tiled), sw, (unsigned long long)x);
      }
    return 0;
  }
  if (mode == "tempo") {
    g_mem.resize(8u << 20); for (auto& b : g_mem) b = uint8_t(rng());
    for (uint32_t f : {kDXT1, kDXT5}) {
      TextureFetch t{}; t.format = f; t.width = t.height = 512; t.pitch = 512; t.endian = 1; t.tiled = true; t.dimension = 1; t.swizzle = 0x688;
      std::vector<uint8_t> out; double best = 1e9;
      for (int k = 0; k < 12; ++k) { auto a = std::chrono::steady_clock::now(); DecodeLevel0(Read, t, out); best = std::min(best, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - a).count()); }
      std::printf("formato %u 512x512: %.2f ms (melhor de 12)\n", f, best);
    }
    return 0;
  }
#if defined(__aarch64__) && defined(__ARM_NEON)
  auto check = [&](int f, uint32_t en, const uint8_t* raw) {
    uint8_t e[16] = {}, px[16][4], dst[4][24]; const uint32_t n = f == 1 ? 8 : 16;
    std::memcpy(e, raw, n); Swap(e, n, en);
    DecodeColorBlock(e + (f == 1 ? 0 : 8), px, f == 1, false);
    if (f == 5) DecodeAlpha5(e, px);
    if (f == 3) for (int i = 0; i < 16; ++i) px[i][3] = uint8_t(((e[i / 2] >> (4 * (i & 1))) & 15) * 17);
    std::memset(dst, 0xAB, sizeof dst);
    if (f == 1) bc_neon::Block<1>(raw, en, dst[0], 24); else if (f == 3) bc_neon::Block<3>(raw, en, dst[0], 24); else bc_neon::Block<5>(raw, en, dst[0], 24);
    for (int r = 0; r < 4; ++r) {
      if (std::memcmp(dst[r], px[r * 4], 16)) { std::fprintf(stderr, "DIFERENTE formato %d endian %u linha %d\n", f, en, r); std::exit(1); }
      for (int i = 16; i < 24; ++i) if (dst[r][i] != 0xAB) { std::fprintf(stderr, "escreveu fora\n"); std::exit(1); }
    }
  };
  uint8_t raw[16]; size_t n = 0;
  for (uint32_t k = 0; k < 400000; ++k) for (int f : {1, 3, 5}) {
    for (int i = 0; i < 2; ++i) { uint64_t v = rng(); std::memcpy(raw + 8 * i, &v, 8); }
    if (k % 5 == 0) { raw[10] = raw[8]; raw[11] = raw[9]; raw[2] = raw[0]; raw[3] = raw[1]; }  // pontas iguais
    check(f, k & 3, raw); ++n;
  }
  for (uint32_t a = 0; a < 65536; ++a) {  // toda dupla de alfas e toda dupla (cor, 0..) de pontas
    raw[0] = uint8_t(a); raw[1] = uint8_t(a >> 8); const uint64_t idx = 0xFAC688FAC688ull; std::memcpy(raw + 2, &idx, 6);
    raw[8] = uint8_t(a); raw[9] = uint8_t(a >> 8); raw[10] = uint8_t(a >> 3); raw[11] = uint8_t(a * 7 >> 5); raw[12] = raw[13] = raw[14] = raw[15] = 0xE4;
    check(5, 0, raw); check(1, 0, raw + 8); n += 2;
  }
  std::printf("bc_neon OK: %zu blocos iguais\n", n);
#else
  std::puts("bc_neon: só em aarch64");
#endif
}
