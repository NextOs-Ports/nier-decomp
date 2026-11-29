#include "particle_math.h"
#include <algorithm>
#include <cstdio>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

using namespace nier::guest;

// A política de threads (port/src/thread_policy.cpp, MAESTRO) dá prioridade à lógica quando ela se declara.
// 825C3C20 só roda na thread de lógica, várias vezes por quadro na gameplay (perfil da vila no PC, 29/11).
extern "C" __attribute__((weak)) void nier_declare_logic();

namespace {
using nier::particle::load;
using nier::particle::Vector;

Vector xyz(Vector v) { return simde_mm_blend_ps(v, simde_mm_setzero_ps(), 1); }
Vector absolute(Vector v) { return simde_mm_andnot_ps(simde_mm_set1_ps(-0.f), v); }
Vector yzx(Vector v) { return simde_mm_shuffle_ps(v, v, 0x9c); }
Vector zxy(Vector v) { return simde_mm_shuffle_ps(v, v, 0x78); }
bool outside(Vector distance, Vector radius) {
    return (simde_mm_movemask_ps(simde_mm_cmpgt_ps(absolute(distance), radius)) & 14) != 0;
}

struct Segment {
    Vector midpoint, half, padded;
    bool intersects(Vector low, Vector high) const {
        const auto center = xyz(simde_mm_mul_ps(simde_mm_add_ps(low, high), simde_mm_set1_ps(.5f)));
        const auto extent = simde_mm_sub_ps(high, center);
        const auto delta = simde_mm_sub_ps(midpoint, center);
        if (outside(delta, simde_mm_add_ps(extent, padded)))
            return false;
        const auto cross =
            simde_mm_sub_ps(simde_mm_mul_ps(yzx(half), zxy(delta)), simde_mm_mul_ps(zxy(half), yzx(delta)));
        const auto limit = simde_mm_add_ps(simde_mm_mul_ps(zxy(extent), yzx(padded)),
                                           simde_mm_mul_ps(yzx(extent), zxy(padded)));
        return !outside(cross, limit);
    }
};

float inverse(float n) {
    float r = 1.f / n;
    // Two refinements keep points on cell boundaries in the guest's cell.
    for (unsigned i = 0; i < 2; ++i)
        r += (1.f - n * r) * r;
    return r;
}
struct Axis {
    float start, end, invDelta;
    int step;
};
struct CellAxis {
    uint32_t cell, end;
    float next, increment;
};
CellAxis gridAxis(const Axis &axis, float size, bool shifted) {
    const float offset = shifted ? -(size * .25f) : 0.f;
    const float start = axis.start + offset, end = axis.end + offset;
    const float scale = inverse(size);
    const float cell = std::floor(start * scale);
    const float low = cell * size;
    const float distance = axis.start > axis.end ? start - low : (low + size) - start;
    return {fctiwz(cell), fctiwz(std::floor(end * scale)), distance * axis.invDelta, size * axis.invDelta};
}
// Cópia compacta das listas do hash (só no jogo). Cada balde guarda, na ordem da lista, o endereço do nó e o centro e
// a extensão da caixa já calculados: a varredura deixa de seguir ponteiros frios (metade do custo no A35). A cópia
// vale enquanto a cabeça da lista for a mesma e nenhum gancho de inserir, remover ou mover nó tiver tocado o balde
// (port/src/spatial_hooks.cpp). NIER_SQ_CACHE=0 desliga; NIER_SQ_VERIFY=1 confere cada balde com a lista viva.
struct CachedBox {
    Vector center, extent, extentZxy, extentYzx;
};
struct CachedList {
    uint32_t head = 0;
    bool valid = false;
    size_t count = 0, groups = 0, groupsPadded = 0;
    // Nós reordenados no espaço em grupos de 4 (um grupo = uma leva do teste por eixo). `order` guarda a posição de
    // cada um na lista do jogo, para os acertos saírem na ordem original.
    std::vector<uint32_t> nodes, order;
    std::vector<CachedBox> boxes; // só para os poucos que passam do teste por eixo
    std::vector<Vector> lows, highs; // caixa exata do nó (mínimo e máximo como o jogo lê), para a consulta por esfera
    std::vector<float> pads;         // extensão + folga de cada nó: 3 faixas de 4*groups floats (esfera)
    std::vector<float> axes;      // centro x,y,z e extensão x,y,z de cada nó: 6 faixas de 4*groups floats
    std::vector<float> bounds;    // mínimo x,y,z e máximo x,y,z de cada grupo, com folga: 6 faixas de groupsPadded
};
struct GridCache {
    uint32_t table = 0, bins = 0;
    std::vector<CachedList> lists;
};
std::mutex cacheMutex;
std::unordered_map<uint32_t, GridCache> caches;
const bool cacheOn = !(std::getenv("NIER_SQ_CACHE") && std::getenv("NIER_SQ_CACHE")[0] == '0');
const bool cacheVerify = std::getenv("NIER_SQ_VERIFY") != nullptr;
uint64_t verifyChecked = 0, verifyBad = 0;

struct SegmentFast {
    Vector midpoint, padded, halfYzx, halfZxy, paddedYzx, paddedZxy;
    explicit SegmentFast(const Segment &s)
        : midpoint(s.midpoint), padded(s.padded), halfYzx(yzx(s.half)), halfZxy(zxy(s.half)), paddedYzx(yzx(s.padded)),
          paddedZxy(zxy(s.padded)) {}
    // Mesmas operações e na mesma ordem de Segment::intersects, com as partes fixas da caixa já prontas.
    // Segunda metade de Segment::intersects, com as mesmas operações na mesma ordem; a primeira (por eixo) já passou.
    bool crosses(const CachedBox &b) const {
        const auto delta = simde_mm_sub_ps(midpoint, b.center);
        const auto cross = simde_mm_sub_ps(simde_mm_mul_ps(halfYzx, zxy(delta)), simde_mm_mul_ps(halfZxy, yzx(delta)));
        const auto limit = simde_mm_add_ps(simde_mm_mul_ps(b.extentZxy, paddedYzx), simde_mm_mul_ps(b.extentYzx, paddedZxy));
        return !outside(cross, limit);
    }
};
[[gnu::hot]] void fill(CachedList &list, const uint8_t *base, uint32_t head) {
    struct Item {
        uint32_t node, position;
        CachedBox box;
        Vector low, high;
        float c[4], e[4];
    };
    static thread_local std::vector<Item> items;
    items.clear();
    for (uint32_t node = head; node; node = ld32(base, node + 32)) {
        const auto low = load(base, node & ~15u), high = load(base, (node + 16) & ~15u);
        const auto center = xyz(simde_mm_mul_ps(simde_mm_add_ps(low, high), simde_mm_set1_ps(.5f)));
        const auto extent = simde_mm_sub_ps(high, center);
        Item item{node, uint32_t(items.size()), {center, extent, zxy(extent), yzx(extent)}, low, high, {}, {}};
        simde_mm_storeu_ps(item.c, center);
        simde_mm_storeu_ps(item.e, extent);
        items.push_back(item);
    }
    // Divide pela mediana do eixo mais espalhado até sobrar grupos de 4: vizinhos ficam juntos e o limite do grupo aperta.
    const auto split = [](auto &&self, Item *first, Item *last) -> void {
        const size_t n = size_t(last - first);
        if (n <= 4)
            return;
        int axis = 1;
        float best = -1;
        for (int k = 1; k <= 3; ++k) {
            float lo = first->c[k], hi = lo;
            for (Item *i = first; i != last; ++i) {
                lo = std::min(lo, i->c[k]);
                hi = std::max(hi, i->c[k]);
            }
            if (hi - lo > best) {
                best = hi - lo;
                axis = k;
            }
        }
        Item *middle = first + ((n / 2 + 3) & ~size_t(3));
        if (middle >= last)
            middle = first + 4;
        std::nth_element(first, middle, last, [axis](const Item &a, const Item &b) { return a.c[axis] < b.c[axis]; });
        self(self, first, middle);
        self(self, middle, last);
    };
    split(split, items.data(), items.data() + items.size());
    const size_t n = items.size(), groups = (n + 3) / 4, groupsPadded = (groups + 3) & ~size_t(3);
    list.count = n;
    list.groups = groups;
    list.groupsPadded = groupsPadded;
    list.nodes.resize(n);
    list.order.resize(n);
    list.boxes.resize(n);
    list.lows.resize(n);
    list.highs.resize(n);
    list.axes.assign(groups * 4 * 6, 0.f);
    list.pads.assign(groups * 4 * 3, 0.f);
    // Grupo de enchimento: mínimo acima de qualquer segmento, sempre rejeitado.
    list.bounds.assign(groupsPadded * 6, 3e38f);
    for (size_t g = 0; g < groups; ++g) {
        float lo[3] = {3e38f, 3e38f, 3e38f}, hi[3] = {-3e38f, -3e38f, -3e38f};
        bool finite = true;
        for (size_t i = g * 4; i < std::min(n, g * 4 + 4); ++i) {
            const Item &item = items[i];
            list.nodes[i] = item.node;
            list.order[i] = item.position;
            list.boxes[i] = item.box;
            list.lows[i] = item.low;
            list.highs[i] = item.high;
            for (int k = 0; k < 3; ++k) {
                const float c = item.c[k + 1], e = item.e[k + 1];
                list.axes[groups * 4 * k + i] = c;
                list.axes[groups * 4 * (3 + k) + i] = e;
                // Folga centenas de vezes maior que o arredondamento do teste exato: o grupo nunca rejeita um nó que passaria.
                const float margin = 1e-4f * (std::abs(c) + std::abs(e)) + 1e-3f;
                list.pads[groups * 4 * k + i] = e + margin;
                finite = finite && std::isfinite(c) && std::isfinite(e) && e >= 0;
                lo[k] = std::min(lo[k], c - e - margin);
                hi[k] = std::max(hi[k], c + e + margin);
            }
        }
        for (int k = 0; k < 3; ++k) {
            // Caixa estranha (NaN, infinito, extensão negativa): o grupo sempre passa para o teste exato.
            list.bounds[groupsPadded * k + g] = finite ? lo[k] : -3e38f;
            list.bounds[groupsPadded * (3 + k) + g] = finite ? hi[k] : 3e38f;
        }
    }
    list.head = head;
    list.valid = true;
}

Axis makeAxis(float start, float end) {
    const float delta = std::abs(end - start);
    return {start, end, inverse(std::max(delta, 1e-6f)), int(end > start) - int(start > end)};
}
} // namespace

// Chamado pelos ganchos do jogo quando um nó entra, sai ou muda de caixa no balde.
extern "C" void nier_sq_invalidate(uint32_t grid, uint32_t bucket) {
    std::lock_guard lock(cacheMutex);
    const auto it = caches.find(grid);
    if (it == caches.end())
        return;
    if (bucket < it->second.lists.size())
        it->second.lists[bucket].valid = false;
    else
        for (auto &l : it->second.lists)
            l.valid = false;
}

// Sweep a segment through the X/Z spatial hash. Four offset grids share the
// visit stamps. Test the segment against each box before appending its address.
namespace {
[[gnu::hot]] void sweepSegment(PPCContext &ctx, uint8_t *base) {
    const uint32_t grid = ctx.r3.u32, ray = ctx.r4.u32 & ~15u, slot = ctx.r5.u32 * 4;
    const uint32_t count = ld32(base, grid + 100) + slot;
    const uint32_t result = ld32(base, ld32(base, grid + 120) + slot);
    st32(base, count, 0);
    st32(base, grid + 104, 0);
    st32(base, grid + 108, 0);
    st32(base, grid, 0);
    if (!ld32(base, grid + 52)) {
        ctx.r3.u64 = 0;
        return;
    }
    ctx.fpscr.enableFlushMode();
    const auto origin4 = load(base, ray);
    const auto factor = simde_mm_shuffle_ps(origin4, origin4, 0);
    const auto origin = xyz(origin4), direction = load(base, ray + 16);
    const auto end = simde_mm_add_ps(origin, xyz(simde_mm_mul_ps(direction, factor)));
    const auto half = xyz(simde_mm_mul_ps(direction, simde_mm_mul_ps(factor, simde_mm_set1_ps(.5f))));
    const Segment segment{simde_mm_add_ps(origin, half), half,
                          simde_mm_add_ps(absolute(half), simde_mm_set1_ps(.0001f))};
    float p[4], q[4];
    simde_mm_storeu_ps(p, origin);
    simde_mm_storeu_ps(q, end);
    const Axis x = makeAxis(p[3], q[3]), z = makeAxis(p[1], q[1]);
    float cellX = ldf(base, (grid + 16) & ~15u), cellZ = ldf(base, ((grid + 16) & ~15u) + 8);
    uint64_t enabled = ld64(base, grid + 56);
    st32(base, grid + 96, ld32(base, grid + 96) + 1);
    uint32_t tested = 0, levelHash = 0;
#if !defined(NIER_VERIFY)
    const bool cached = cacheOn;
#else
    const bool cached = false;
#endif
    std::unique_lock<std::mutex> lock(cacheMutex, std::defer_lock);
    GridCache *cache = nullptr;
    const SegmentFast fast(segment);
    float m[4], pd[4];
    simde_mm_storeu_ps(m, segment.midpoint);
    simde_mm_storeu_ps(pd, segment.padded);
    const Vector mid[3] = {simde_mm_set1_ps(m[1]), simde_mm_set1_ps(m[2]), simde_mm_set1_ps(m[3])};
    const Vector pad[3] = {simde_mm_set1_ps(pd[1]), simde_mm_set1_ps(pd[2]), simde_mm_set1_ps(pd[3])};
    // Alcance do segmento por eixo, com a mesma folga generosa dos limites de grupo. NaN nunca rejeita.
    Vector segLow[3], segHigh[3];
    for (int k = 0; k < 3; ++k) {
        const float margin = 1e-4f * (std::abs(m[k + 1]) + std::abs(pd[k + 1])) + 1e-3f;
        segLow[k] = simde_mm_set1_ps(m[k + 1] - pd[k + 1] - margin);
        segHigh[k] = simde_mm_set1_ps(m[k + 1] + pd[k + 1] + margin);
    }
    static thread_local std::vector<uint64_t> hits;
    if (cached) {
        lock.lock();
        cache = &caches[grid];
        const uint32_t table = ld32(base, grid + 88), bins = ld32(base, grid + 72);
        if (cache->table != table || cache->bins != bins || cache->lists.size() != bins) {
            cache->table = table;
            cache->bins = bins;
            cache->lists.assign(bins, {});
        }
    }
    for (int level = 0; enabled && level < int32_t(ld32(base, grid + 68)); ++level) {
        if (enabled & 1) {
            for (unsigned corner = 0; corner < 4; ++corner) {
                auto a = gridAxis(x, cellX, corner & 1);
                auto b = gridAxis(z, cellZ, corner & 2);
                for (;;) {
                    const uint32_t bins = ld32(base, grid + 72);
                    const uint32_t hash = levelHash - a.cell * 0x72594cbdu - b.cell * 0x27e9c7bfu;
                    const uint32_t index = bins ? hash % bins : hash, bucket = index * 4;
                    const uint32_t stamp = ld32(base, grid + 96);
                    const uint32_t mark = ld32(base, grid + 112) + bucket;
                    if (ld32(base, mark) != stamp) {
                        st32(base, mark, stamp);
                        const uint32_t head = ld32(base, ld32(base, grid + 88) + bucket);
                        if (cache && index < cache->lists.size()) {
                            CachedList &list = cache->lists[index];
                            if (!list.valid || list.head != head)
                                fill(list, base, head);
                            tested += uint32_t(list.count);
                            hits.clear();
                            const float *axes = list.axes.data(), *bounds = list.bounds.data();
                            const size_t stride = list.groups * 4, gp = list.groupsPadded;
                            for (size_t g0 = 0; g0 < gp; g0 += 4) {
                                // Grupos cujo limite o segmento não alcança em algum eixo ficam fora sem olhar os nós.
                                auto miss = simde_mm_setzero_ps();
                                for (int k = 0; k < 3; ++k) {
                                    miss = simde_mm_or_ps(miss, simde_mm_cmpgt_ps(segLow[k], simde_mm_loadu_ps(bounds + gp * (3 + k) + g0)));
                                    miss = simde_mm_or_ps(miss, simde_mm_cmplt_ps(segHigh[k], simde_mm_loadu_ps(bounds + gp * k + g0)));
                                }
                                for (unsigned live = ~unsigned(simde_mm_movemask_ps(miss)) & 15u; live; live &= live - 1) {
                                    const size_t i = (g0 + size_t(__builtin_ctz(live))) * 4;
                                    // |meio - centro| > extensão + folga em algum eixo: fora (igual a outside(), nó a nó).
                                    auto out = simde_mm_setzero_ps();
                                    for (int k = 0; k < 3; ++k) {
                                        const auto d = simde_mm_sub_ps(mid[k], simde_mm_loadu_ps(axes + stride * k + i));
                                        const auto r = simde_mm_add_ps(simde_mm_loadu_ps(axes + stride * (3 + k) + i), pad[k]);
                                        out = simde_mm_or_ps(out, simde_mm_cmpgt_ps(absolute(d), r));
                                    }
                                    unsigned pass = ~unsigned(simde_mm_movemask_ps(out)) & 15u;
                                    if (i + 4 > list.count)
                                        pass &= (1u << (list.count - i)) - 1;
                                    for (; pass; pass &= pass - 1) {
                                        const size_t j = i + size_t(__builtin_ctz(pass));
                                        if (fast.crosses(list.boxes[j]))
                                            hits.push_back(uint64_t(list.order[j]) << 32 | list.nodes[j]);
                                    }
                                }
                            }
                            if (hits.size() > 1)
                                std::sort(hits.begin(), hits.end());
                            if (cacheVerify) [[unlikely]] {
                                // Lista viva pelo caminho original contra o resultado do caminho compacto.
                                size_t at = 0, live = 0;
                                bool same = true;
                                for (uint32_t node = head; node; node = ld32(base, node + 32), ++live)
                                    if (segment.intersects(load(base, node & ~15u), load(base, (node + 16) & ~15u)))
                                        same = same && at < hits.size() && uint32_t(hits[at++]) == node;
                                same = same && at == hits.size() && live == list.count;
                                ++verifyChecked;
                                if (!same)
                                    ++verifyBad;
                                if (!same || verifyChecked % 500000 == 0)
                                    std::fprintf(stderr, "[nier-sq] conferidos %llu baldes, %llu diferentes\n",
                                                 (unsigned long long)verifyChecked, (unsigned long long)verifyBad);
                            }
                            for (const uint64_t hit : hits) {
                                st32(base, result + ld32(base, count) * 4, uint32_t(hit));
                                st32(base, count, ld32(base, count) + 1);
                            }
                        } else {
                            // Lista ligada fria: o A35 é em ordem, então o próximo nó é pedido antes do teste deste.
                            for (uint32_t node = head, next; node; node = next) {
                                next = ld32(base, node + 32);
                                __builtin_prefetch(base + next);
                                ++tested;
                                if (segment.intersects(load(base, node & ~15u), load(base, (node + 16) & ~15u))) {
                                    st32(base, result + ld32(base, count) * 4, node);
                                    st32(base, count, ld32(base, count) + 1);
                                }
                            }
                        }
                    }
                    if (a.next > b.next) {
                        if (b.cell == b.end)
                            break;
                        b.cell += z.step;
                        b.next += b.increment;
                    } else {
                        if (a.cell == a.end)
                            break;
                        a.cell += x.step;
                        a.next += a.increment;
                    }
                }
            }
        }
        enabled >>= 1;
        levelHash += 0xcb1ab31fu;
        cellX *= 2;
        cellZ *= 2;
    }
    ctx.fpscr.disableFlushMode();
    st32(base, grid, tested);
    ctx.r3.u64 = ld32(base, count);
}

// 825C4160: esfera (centro xyz, raio em w) contra o mesmo hash, numa grade só por nível. Acha o ponto da caixa mais
// perto do centro e guarda o nó se a distância² não passar do raio². Com a cópia compacta, grupos e nós longe da
// esfera em algum eixo saem sem seguir a lista; os que sobram fazem o teste exato com as mesmas operações da tradução.
[[gnu::hot]] void sphereQuery(PPCContext &ctx, uint8_t *base) {
    const uint32_t grid = ctx.r3.u32, sphere = ctx.r4.u32, slot = ctx.r5.u32 * 4;
    const uint32_t count = ld32(base, grid + 100) + slot;
    const uint32_t result = ld32(base, ld32(base, grid + 120) + slot);
    st32(base, count, 0);
    st32(base, grid + 104, 0);
    st32(base, grid + 108, 0);
    st32(base, grid, 0);
    if (!ld32(base, grid + 52)) {
        ctx.r3.u64 = 0;
        return;
    }
    const auto zero = simde_mm_setzero_ps();
    const auto s = load(base, sphere);
    const auto radius = simde_mm_castsi128_ps(simde_mm_shuffle_epi32(simde_mm_castps_si128(s), 0x0));
    const auto center = xyz(s), radiusXyz = xyz(radius);
    const auto boxLow = simde_mm_sub_ps(center, radiusXyz), boxHigh = simde_mm_add_ps(center, radiusXyz);
    const auto radius2 = simde_mm_mul_ps(radius, radius);
    const auto scale = load(base, 0x8201FCD0u), grow = load(base, 0x82019ED0u);
    auto cell = load(base, grid + 16);
    uint64_t enabled = ld64(base, grid + 56);
    const int32_t levels = int32_t(ld32(base, grid + 68));
    st32(base, grid + 96, ld32(base, grid + 96) + 1);
    uint32_t tested = 0, levelHash = 0;
#if !defined(NIER_VERIFY)
    const bool cached = cacheOn;
#else
    const bool cached = false;
#endif
    std::unique_lock<std::mutex> lock(cacheMutex, std::defer_lock);
    GridCache *cache = nullptr;
    // Alcance da esfera por eixo, com folga larga (|r| porque o teste exato usa r²). NaN nunca rejeita.
    float c4[4], r4[4];
    simde_mm_storeu_ps(c4, center);
    simde_mm_storeu_ps(r4, radius);
    const float r = std::abs(r4[0]);
    Vector mid[3], reach[3], sLow[3], sHigh[3];
    for (int k = 0; k < 3; ++k) {
        const float c = c4[k + 1], pad = r * 1.0001f + 1e-4f * std::abs(c) + 1e-3f;
        mid[k] = simde_mm_set1_ps(c);
        reach[k] = simde_mm_set1_ps(pad);
        sLow[k] = simde_mm_set1_ps(c - pad);
        sHigh[k] = simde_mm_set1_ps(c + pad);
    }
    if (cached) {
        lock.lock();
        cache = &caches[grid];
        const uint32_t table = ld32(base, grid + 88), bins = ld32(base, grid + 72);
        if (cache->table != table || cache->bins != bins || cache->lists.size() != bins) {
            cache->table = table;
            cache->bins = bins;
            cache->lists.assign(bins, {});
        }
    }
    const auto inside = [&](Vector low, Vector high) {
        const auto nearest = simde_mm_min_ps(simde_mm_max_ps(center, low), high);
        const auto d = simde_mm_sub_ps(nearest, center);
        return simde_mm_movemask_ps(simde_mm_cmpge_ps(radius2, simde_mm_dp_ps(d, d, 0xEF))) == 15;
    };
    static thread_local std::vector<uint64_t> hits;
    ctx.fpscr.enableFlushMode();
    if (levels > 0)
        for (int32_t level = 0; enabled; ) {
            if (enabled & 1) {
                // Mesma conta da tradução: recíproco com dois refinamentos, piso no mínimo e teto no máximo.
                const auto one = simde_mm_set1_ps(1.f);
                auto inv = simde_mm_div_ps(one, cell);
                const auto sign = simde_mm_castsi128_ps(simde_mm_set1_epi32(int(0x80000000)));
                inv = simde_mm_add_ps(simde_mm_mul_ps(simde_mm_xor_ps(simde_mm_sub_ps(simde_mm_mul_ps(cell, inv), one), sign), inv), inv);
                inv = simde_mm_add_ps(simde_mm_mul_ps(simde_mm_xor_ps(simde_mm_sub_ps(simde_mm_mul_ps(cell, inv), one), sign), inv), inv);
                inv = xyz(inv);
                const auto shifted = simde_mm_sub_ps(boxLow, xyz(simde_mm_mul_ps(cell, scale)));
                const auto low = simde_mm_round_ps(simde_mm_mul_ps(shifted, inv), SIMDE_MM_FROUND_TO_NEG_INF | SIMDE_MM_FROUND_NO_EXC);
                const auto high = simde_mm_round_ps(simde_mm_mul_ps(boxHigh, inv), SIMDE_MM_FROUND_TO_POS_INF | SIMDE_MM_FROUND_NO_EXC);
                float lo[4], hi[4];
                simde_mm_storeu_ps(lo, low);
                simde_mm_storeu_ps(hi, high);
                const int32_t x0 = int32_t(fctiwz(double(lo[3]))), x1 = int32_t(fctiwz(double(hi[3])));
                const int32_t z0 = int32_t(fctiwz(double(lo[1]))), z1 = int32_t(fctiwz(double(hi[1])));
                if (x0 <= x1) {
                    uint32_t rowHash = uint32_t(x0) * 0x8DA6B343u;
                    for (uint32_t xs = uint32_t(x1 - x0) + 1; xs; --xs, rowHash -= 0x72594CBDu) {
                        if (z0 > z1)
                            continue;
                        const uint32_t row = rowHash + levelHash;
                        uint32_t colHash = uint32_t(z0) * 0x27E9C7BFu;
                        for (uint32_t zs = uint32_t(z1 - z0) + 1; zs; --zs, colHash += 0x27E9C7BFu) {
                            const uint32_t bins = ld32(base, grid + 72), hash = row - colHash;
                            const uint32_t index = bins ? hash % bins : hash, bucket = index * 4;
                            const uint32_t stamp = ld32(base, grid + 96), mark = ld32(base, grid + 112) + bucket;
                            if (ld32(base, mark) == stamp)
                                continue;
                            st32(base, mark, stamp);
                            const uint32_t head = ld32(base, ld32(base, grid + 88) + bucket);
                            if (!head)
                                continue;
                            if (cache && index < cache->lists.size()) {
                                CachedList &list = cache->lists[index];
                                if (!list.valid || list.head != head)
                                    fill(list, base, head);
                                tested += uint32_t(list.count);
                                hits.clear();
                                const float *axes = list.axes.data(), *pads = list.pads.data(), *bounds = list.bounds.data();
                                const size_t stride = list.groups * 4, gp = list.groupsPadded;
                                for (size_t g0 = 0; g0 < gp; g0 += 4) {
                                    auto miss = simde_mm_setzero_ps();
                                    for (int k = 0; k < 3; ++k) {
                                        miss = simde_mm_or_ps(miss, simde_mm_cmpgt_ps(sLow[k], simde_mm_loadu_ps(bounds + gp * (3 + k) + g0)));
                                        miss = simde_mm_or_ps(miss, simde_mm_cmplt_ps(sHigh[k], simde_mm_loadu_ps(bounds + gp * k + g0)));
                                    }
                                    for (unsigned live = ~unsigned(simde_mm_movemask_ps(miss)) & 15u; live; live &= live - 1) {
                                        const size_t i = (g0 + size_t(__builtin_ctz(live))) * 4;
                                        auto out = simde_mm_setzero_ps();
                                        for (int k = 0; k < 3; ++k) {
                                            const auto d = simde_mm_sub_ps(mid[k], simde_mm_loadu_ps(axes + stride * k + i));
                                            const auto lim = simde_mm_add_ps(simde_mm_loadu_ps(pads + stride * k + i), reach[k]);
                                            out = simde_mm_or_ps(out, simde_mm_cmpgt_ps(absolute(d), lim));
                                        }
                                        unsigned pass = ~unsigned(simde_mm_movemask_ps(out)) & 15u;
                                        if (i + 4 > list.count)
                                            pass &= (1u << (list.count - i)) - 1;
                                        for (; pass; pass &= pass - 1) {
                                            const size_t j = i + size_t(__builtin_ctz(pass));
                                            if (inside(list.lows[j], list.highs[j]))
                                                hits.push_back(uint64_t(list.order[j]) << 32 | list.nodes[j]);
                                        }
                                    }
                                }
                                if (hits.size() > 1)
                                    std::sort(hits.begin(), hits.end());
                                if (cacheVerify) [[unlikely]] {
                                    size_t at = 0, live = 0;
                                    bool same = true;
                                    for (uint32_t node = head; node; node = ld32(base, node + 32), ++live)
                                        if (inside(load(base, node), load(base, node + 16)))
                                            same = same && at < hits.size() && uint32_t(hits[at++]) == node;
                                    same = same && at == hits.size() && live == list.count;
                                    ++verifyChecked;
                                    if (!same)
                                        ++verifyBad;
                                    if (!same || verifyChecked % 500000 == 0)
                                        std::fprintf(stderr, "[nier-sq] conferidos %llu baldes, %llu diferentes (esfera)\n",
                                                     (unsigned long long)verifyChecked, (unsigned long long)verifyBad);
                                }
                                for (const uint64_t hit : hits) {
                                    st32(base, result + ld32(base, count) * 4, uint32_t(hit));
                                    st32(base, count, ld32(base, count) + 1);
                                }
                            } else {
                                for (uint32_t node = head, next; node; node = next) {
                                    next = ld32(base, node + 32);
                                    __builtin_prefetch(base + next);
                                    ++tested;
                                    if (inside(load(base, node), load(base, node + 16))) {
                                        st32(base, result + ld32(base, count) * 4, node);
                                        st32(base, count, ld32(base, count) + 1);
                                    }
                                }
                            }
                        }
                    }
                }
            }
            cell = xyz(simde_mm_mul_ps(cell, grow));
            ++level;
            enabled >>= 1;
            levelHash += 0xCB1AB31Fu;
            if (level >= int32_t(ld32(base, grid + 68)))
                break;
        }
    ctx.fpscr.disableFlushMode();
    st32(base, grid, tested);
    ctx.r3.u64 = ld32(base, count);
}
} // namespace
NIER_DECOMP(sub_825C3C20) {
    static thread_local bool declared = false;
    if (!declared) [[unlikely]] {
        declared = true;
        if (nier_declare_logic)
            nier_declare_logic();
    }
    sweepSegment(ctx, base);
}
NIER_VERIFY_SPEC(sub_825C3C20, 0x825C3C20, "fixture=spatial_hash");

// NIER_SPHERE=0 devolve a consulta por esfera à tradução original (A/B no aparelho sem outra build).
DECLARE_REX_FUNC(__imp__sub_825C4160);
NIER_DECOMP(sub_825C4160) {
#if !defined(NIER_VERIFY)
    static const bool translated = std::getenv("NIER_SPHERE") && std::getenv("NIER_SPHERE")[0] == '0';
    if (translated) [[unlikely]] {
        call_guest(ctx, base, __imp__sub_825C4160);
        return;
    }
#endif
    sphereQuery(ctx, base);
}
NIER_VERIFY_SPEC(sub_825C4160, 0x825C4160, "fixture=spatial_hash");
