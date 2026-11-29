#include "particle_math.h"
#include <array>
#include <bit>
using namespace nier::particle;

namespace {
// lvlx zero-fills bytes that would cross its 16-byte block. The three loads
// of one component each are common enough to combine into one byte shuffle.
constexpr auto componentMasks() {
    std::array<std::array<uint8_t,16>,16> masks{};
    for (unsigned offset=0;offset<16;++offset) {
        auto& bytes=masks[offset];
        bytes.fill(0x80);
        for (unsigned lane=0;lane<3;++lane) {
            const unsigned start=4*lane, available=16-((offset+start)&15);
            for (unsigned b=0;b<4 && b<available;++b) bytes[12-start+3-b]=start+b;
        }
    }
    return masks;
}
Vector point(const uint8_t* base,uint32_t src) {
    alignas(16) static constexpr auto masks=componentMasks();
    simde__m128i input;
    if ((src & 4095) <= 4080) {
        input = simde_mm_loadu_si128(reinterpret_cast<const simde__m128i*>(base + src));
    } else {
        input = simde_mm_setzero_si128();
        const unsigned bytes = 8 + std::min(16 - ((src+8)&15), 4u);
        std::memcpy(&input, base + src, bytes);
    }
    const auto shuf=simde_mm_load_si128(reinterpret_cast<const simde__m128i*>(masks[src&15].data()));
    return simde_mm_castsi128_ps(simde_mm_shuffle_epi8(input,shuf));
}
struct Transform { Vector x,y,z,w; };
Transform readTransform(const uint8_t* base,uint32_t pos) {
    return {load(base,pos),load(base,pos+16),load(base,pos+32),load(base,pos+48)};
}
void storePoint(uint8_t* base,uint32_t dst,Vector value) {
    const auto bytes=simde_mm_shuffle_epi8(simde_mm_castps_si128(value),
        simde_mm_loadu_si128(reinterpret_cast<const simde__m128i*>(VectorMaskL)));
    std::memcpy(base+(dst&~3u),&bytes,12);
}
}
NIER_DECOMP(sub_825BD280) {
    const uint32_t mesh=ld32(base,ctx.r3.u32+16);
    const int32_t count=int32_t(ld32(base,ctx.r4.u32+4));
    const uint32_t matrix=(ctx.r5.u32 + ld16(base,mesh+156)*64)&~15u;
    uint32_t src=ld32(base,mesh+140),dst=ld32(base,mesh+24)&~3u;
    if (count<=0) return;
    ctx.r3.s64=int32_t(0x820007A4);
    ctx.fpscr.enableFlushMode();
    const uint64_t end=uint64_t(dst)+uint64_t(count)*12;
    const bool shared=end>0x100000000ull || (matrix<end && uint64_t(matrix)+64>dst);
    Transform m=readTransform(base,matrix);
    for (int32_t i=0;i<count;++i,src+=12,dst+=12) {
        const Vector p=point(base,src);
        if (shared) m=readTransform(base,matrix);
        const Vector a=simde_mm_add_ps(simde_mm_mul_ps(m.z,simde_mm_shuffle_ps(p,p,85)),
                                       simde_mm_mul_ps(m.x,simde_mm_shuffle_ps(p,p,255)));
        const Vector b=simde_mm_add_ps(simde_mm_mul_ps(m.y,simde_mm_shuffle_ps(p,p,170)),m.w);
        storePoint(base,dst,simde_mm_add_ps(a,b));
    }
}
NIER_VERIFY_SPEC(sub_825BD280,0x825BD280,"fixture=collision_xyz nan=payload");
