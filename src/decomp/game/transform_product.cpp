#include "particle_math.h"

// Compose four rows. The two partial sums are rounded independently. All
// operands are read before the first store because the result may alias either.
NIER_DECOMP(sub_82101328) {
    using namespace nier::particle;
    composeRows(ctx,base,ctx.r3.u32,ctx.r4.u32,ctx.r5.u32);
}
NIER_VERIFY_SPEC(sub_82101328,0x82101328,"r3=bptr r4=bptr r5=bptr fixture=matrix_alias nan=payload");
