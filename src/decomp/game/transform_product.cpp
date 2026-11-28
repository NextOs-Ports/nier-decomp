#include "particle_math.h"

// Compose four rows. The two partial sums are rounded independently. All
// operands are read before the first store because the result may alias either.
NIER_DECOMP(sub_82101328) {
    using namespace nier::particle;
    ctx.fpscr.enableFlushMode();
    const Vector a0 = load(base,ctx.r4.u32), a1 = load(base,ctx.r4.u32+16);
    const Vector a2 = load(base,ctx.r4.u32+32), a3 = load(base,ctx.r4.u32+48);
    Vector product[4];
    for (unsigned row = 0; row < 4; ++row) {
        const Vector b = load(base,ctx.r5.u32+16*row);
        const Vector x = simde_mm_shuffle_ps(b,b,0xff), y = simde_mm_shuffle_ps(b,b,0xaa);
        const Vector z = simde_mm_shuffle_ps(b,b,0x55), w = simde_mm_shuffle_ps(b,b,0x00);
        const Vector even = ordered_add(ordered_mul(a2,z), ordered_mul(a0,x));
        const Vector odd = ordered_add(ordered_mul(a3,w), ordered_mul(a1,y));
        product[row] = ordered_add(even,odd);
    }
    for (unsigned row = 0; row < 4; ++row) store(base,ctx.r3.u32 + row*16,product[row]);
}
NIER_VERIFY_SPEC(sub_82101328,0x82101328,"r3=bptr r4=bptr r5=bptr fixture=matrix_alias nan=payload");
