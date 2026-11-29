// Avisa a cópia compacta do hash espacial (src/decomp/game/spatial_query.cpp) quando o jogo insere, remove ou move um
// nó. O nó guarda o estado em +40 (3 = na lista) e o balde em +44; a grade vem em r3 e o nó em r4.
#include "generated/default/nier_pch.h"

extern "C" void __imp__sub_825C36E0(PPCContext&, uint8_t*);
extern "C" void __imp__sub_825C3A30(PPCContext&, uint8_t*);
extern "C" void __imp__sub_825C5118(PPCContext&, uint8_t*);
extern "C" void nier_sq_invalidate(uint32_t grid, uint32_t bucket);
namespace {
uint32_t bucketOf(uint8_t* base, uint32_t node) { return __builtin_bswap16(*reinterpret_cast<const uint16_t*>(base + node + 44)); }
bool listed(uint8_t* base, uint32_t node) { return __builtin_bswap16(*reinterpret_cast<const uint16_t*>(base + node + 40)) >= 3; }
template <class F> [[gnu::hot]] void around(PPCContext& ctx, uint8_t* base, F call) {
    const uint32_t grid = ctx.r3.u32, node = ctx.r4.u32;
    if (node && listed(base, node)) nier_sq_invalidate(grid, bucketOf(base, node));
    call(ctx, base);
    if (node && listed(base, node)) nier_sq_invalidate(grid, bucketOf(base, node));
}
}  // namespace
extern "C" void sub_825C36E0(PPCContext& ctx, uint8_t* base) { around(ctx, base, __imp__sub_825C36E0); }  // remove
extern "C" void sub_825C3A30(PPCContext& ctx, uint8_t* base) { around(ctx, base, __imp__sub_825C3A30); }  // move ou troca a caixa
extern "C" void sub_825C5118(PPCContext& ctx, uint8_t* base) { around(ctx, base, __imp__sub_825C5118); }  // insere
