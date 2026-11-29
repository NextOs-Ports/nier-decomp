#pragma once
#include <nier/decomp.h>
#include <algorithm>

namespace nier::hierarchy {
using namespace nier::guest;
struct Level {
    unsigned terminal, tableBias, tableShift, cellSize;
    PPCFunc *search, *descend, *mark;
};
inline void searchLevel(PPCContext& ctx, uint8_t* base, const Level& layout, bool descending) {
    const uint64_t object=ctx.r3.u64, level=ctx.r4.u64, start=ctx.r5.u64, end=ctx.r6.u64;
    GuestFrame frame(ctx,base,160);
    st32(base,frame.slot(204),uint32_t(end));
    if (uint32_t(level)==layout.terminal) { ctx.r3.u64=start; return; }
    const uint32_t bias=descending ? layout.cellSize-1 : 0;
    uint32_t low=(uint32_t(start)+bias)/layout.cellSize;
    uint32_t high=(uint32_t(end)+bias)/layout.cellSize;
    const uint32_t table=uint32_t(object)+((uint32_t(level)+layout.tableBias)<<layout.tableShift);
    for (;;) {
        ctx.r3.u64=table; ctx.r4.u64=0; ctx.r5.u64=low; ctx.r6.u64=high;
        layout.search(ctx,base);
        const uint64_t cell=ctx.r3.u64;
        if (int32_t(cell)==-1) { ctx.r3.s64=-1; return; }
        const uint32_t first=uint32_t(cell)*layout.cellSize, limit=first+layout.cellSize;
        st32(base,frame.slot(80),limit);
        ctx.r3.u64=object; ctx.r4.u64=level; ctx.r5.u64=first;
        ctx.r6.u64=std::min(limit,uint32_t(end));
        layout.descend(ctx,base);
        const uint64_t found=ctx.r3.u64;
        if (int32_t(found)!=-1) {
            ctx.r3.u64=object; ctx.r4.u64=level; ctx.r5.u64=cell;
            layout.mark(ctx,base); ctx.r3.u64=found;
            return;
        }
        if (descending) high=uint32_t(cell);
        else low=uint32_t(cell)+1;
    }
}
}
