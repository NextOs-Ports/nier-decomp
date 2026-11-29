// The asset tables contain successive byte strings. At an entry boundary two
// zero bytes end the search. A match returns the address of the first equal entry.
#include <nier/decomp.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>

NIER_DECOMP(sub_823D2B28) {
    const char* needle = reinterpret_cast<const char*>(base + ctx.r4.u32);
    for (;;) {
        const char* entry = reinterpret_cast<const char*>(base + ctx.r3.u32);
        if (!entry[0] && !entry[1]) {
            ctx.r3.u64 = 0;
            return;
        }
        if (entry[0] == needle[0] && std::strcmp(entry, needle) == 0) return;
        ctx.r3.u64 += std::strlen(entry) + 1;
    }
}
NIER_VERIFY_SPEC(sub_823D2B28, 0x823D2B28, "fixture=string_table");

// Search the material-record array by its first word. The count is signed
// and duplicate identifiers select the earliest record.
namespace {
int32_t scanMaterials(const uint8_t* base, uint32_t table, int32_t count, uint32_t key) {
    uint32_t address = table + 4;
    for (int32_t i = 0; i < count; ++i, address += 108)
        if (nier::guest::ld32(base, address) == key) return i;
    return -1;
}
#if !defined(NIER_VERIFY)
// Índice chave → primeiro registro (só no jogo). Na vila a tabela tem 1950 registros e a busca linear andava em média
// 851 (falta de cache a cada registro no A35). Acerto do índice é conferido no próprio registro; chave ausente cai na
// busca linear, e se ela achar algo o índice é refeito. NIER_MAT_INDEX=0 desliga; NIER_MAT_VERIFY=1 compara cada
// resposta com a busca linear.
const bool materialIndexOn = !(std::getenv("NIER_MAT_INDEX") && std::getenv("NIER_MAT_INDEX")[0] == '0');
const bool materialVerify = std::getenv("NIER_MAT_VERIFY") != nullptr;
struct MaterialIndex {
    uint32_t table = 0;
    int32_t count = -1;
    std::unordered_map<uint32_t, int32_t> first;
    void build(const uint8_t* base, uint32_t t, int32_t n) {
        table = t;
        count = n;
        first.clear();
        first.reserve(size_t(std::max(n, 0)) * 2);
        uint32_t address = t + 4 + uint32_t(std::max(n, 1) - 1) * 108;
        for (int32_t i = n - 1; i >= 0; --i, address -= 108) first[nier::guest::ld32(base, address)] = i;
    }
};
int32_t indexedMaterial(const uint8_t* base, uint32_t table, int32_t count, uint32_t key) {
    static thread_local MaterialIndex slots[4];
    static thread_local unsigned next = 0;
    MaterialIndex* index = nullptr;
    for (auto& slot : slots)
        if (slot.table == table && slot.count == count) index = &slot;
    if (!index) {
        index = &slots[next++ & 3];
        index->build(base, table, count);
    }
    const auto it = index->first.find(key);
    if (it != index->first.end()) {
        if (nier::guest::ld32(base, table + 4 + uint32_t(it->second) * 108) == key) return it->second;
        index->build(base, table, count);
        return scanMaterials(base, table, count, key);
    }
    const int32_t found = scanMaterials(base, table, count, key);
    if (found >= 0) index->build(base, table, count);
    return found;
}
#endif
} // namespace
NIER_DECOMP(sub_823D5770) {
    const uint32_t table = ctx.r3.u32, key = ctx.r4.u32;
    const int32_t count = int32_t(nier::guest::ld32(base, table));
    int32_t found;
#if !defined(NIER_VERIFY)
    if (materialIndexOn && count > 32) {
        found = indexedMaterial(base, table, count, key);
        if (materialVerify) [[unlikely]] {
            static std::atomic<uint64_t> checked{0}, bad{0};
            const bool same = scanMaterials(base, table, count, key) == found;
            const uint64_t c = ++checked, b = bad += !same;
            if (!same || c % 10000 == 0)
                std::fprintf(stderr, "[nier-mat] conferidas %llu buscas, %llu diferentes\n", (unsigned long long)c,
                             (unsigned long long)b);
        }
    } else
#endif
        found = scanMaterials(base, table, count, key);
    ctx.r3.u64 = found < 0 ? 0 : ctx.r3.u64 + uint64_t(found) * 108 + 4;
}
NIER_VERIFY_SPEC(sub_823D5770, 0x823D5770, "fixture=material_keys");
