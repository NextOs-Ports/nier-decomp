// vmx_swap.h contra a simde original: todas as 16 máscaras de VectorMaskL e a ordem inversa completa, dados aleatórios.
#include <rex/ppc/intrinsics.h>
static simde__m128i old(simde__m128i a, const unsigned char* m) { return simde_mm_shuffle_epi8(a, simde_mm_load_si128((const simde__m128i*)m)); }
static const unsigned char* oldMask() { return VectorMaskL; }
#include "../port/src/vmx_swap.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <time.h>
static double now() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return double(t.tv_sec) * 1e9 + double(t.tv_nsec); }
template <class F> static double medir(F f, int n) { const double t = now(); for (int i = 0; i < n; ++i) f(); return (now() - t) / n; }
alignas(16) static unsigned char A[4096 + 16], B[4096], C[4096];
__attribute__((noinline)) static void antes() { for (int i = 0; i < 4096; i += 16) { simde_mm_store_si128((simde__m128i*)(B + i), old(simde_mm_load_si128((simde__m128i*)(A + i)), oldMask())); asm volatile("" : : : "memory"); } }
__attribute__((noinline)) static void novo() { for (int i = 0; i < 4096; i += 16) { simde_mm_store_si128((simde__m128i*)(C + i), simde_mm_shuffle_epi8(simde_mm_load_si128((simde__m128i*)(A + i)), simde_mm_load_si128((const simde__m128i*)VectorMaskL))); asm volatile("" : : : "memory"); } }
int main() {
  for (int i = 0; i < 4096; ++i) A[i] = (unsigned char)std::rand();
  int bad = std::memcmp(oldMask(), VectorMaskL, 256) != 0;
  for (int n = 0; n < 16; ++n) for (int i = 0; i < 4096; i += 16) {
    const simde__m128i x = simde_mm_load_si128((simde__m128i*)(A + i));
    const simde__m128i p = old(x, oldMask() + 16 * n), q = simde_mm_shuffle_epi8(x, simde_mm_load_si128((const simde__m128i*)&VectorMaskL[16 * n]));
    bad += std::memcmp(&p, &q, 16) != 0;
  }
  const double ta = medir(antes, 200000), tn = medir(novo, 200000);
  bad += std::memcmp(B, C, 4096) != 0;
  std::printf("diferentes: %d; 256 cargas+gravações: antes %.0f ns, novo %.0f ns (%.2fx)\n", bad, ta, tn, ta / tn);
  return bad != 0;
}
