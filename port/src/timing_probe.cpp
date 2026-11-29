// Observa o relógio do jogo e, com NIER_DT_SMOOTH=1, suaviza o passo sem mudar a soma (tempo real).
#include "generated/default/nier_pch.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <atomic>
#include <mutex>
#include <unordered_map>
#if defined(__linux__)
#include <sys/syscall.h>
#include <unistd.h>
#endif

extern "C" void __imp__sub_82596750(PPCContext&, uint8_t*);
extern "C" void __imp__sub_8257AB30(PPCContext&, uint8_t*);
extern "C" void __imp__sub_825611A0(PPCContext&, uint8_t*);
// Papel declarado da thread de lógica (thread_policy.cpp lê). ATENÇÃO: quem atualiza o relógio 85F505E0 NÃO é a
// thread pesada (provado no PC em 29/11: a declarada tinha 156 ticks e a pesada 7361). O gancho certo chama
// nier_declare_logic() uma vez por quadro; enquanto ninguém chamar, a política segue pela escolha por uso de CPU.
std::atomic<int> nier_logic_tid{0};
extern "C" void nier_declare_logic() {
#if defined(__linux__)
    static thread_local int tid = 0;
    if (!tid) tid = int(syscall(SYS_gettid));
    if (nier_logic_tid.load(std::memory_order_relaxed) != tid) nier_logic_tid.store(tid, std::memory_order_relaxed);
#endif
}
namespace {
thread_local uint32_t t_clock = 0; // relógio sendo atualizado por esta thread

// O passo do jogo era o intervalo cru entre quadros (30-90 ms alternando a 20 qps) e o personagem andava aos pulos.
// Aqui o relógio lido avança pela média recente e devolve a diferença aos poucos: a soma continua sendo o tempo
// real, sempre atrás dele (10 ms em média) e nunca à frente. Carregamento ou troca de cena passa sem filtro.
uint64_t smoothTicks(uint64_t previous, uint64_t now) {
    constexpr double kMs = 50000.0; // ticks do guest por ms
    static double average = 0;
    static uint64_t lastOut = 0, lastNow = 0;
    const double lag = double(int64_t(now - previous)) / kMs, raw = double(int64_t(now - lastNow)) / kMs;
    const bool follow = previous == lastOut && lastOut && raw > 0 && raw < 150 && lag > 0 && lag < 250;
    lastNow = now;
    if (!follow) {
        average = 0;
        return lastOut = now;
    }
    average = average ? average + .1 * (raw - average) : raw;
    const double step = std::clamp(average + .12 * (lag - average - 10), average * .7, average * 1.4);
    return lastOut = previous + uint64_t(std::min(step, lag) * kMs);
}
bool enabled() {
    static const bool value = std::getenv("NIER_TIMING_PROBE") != nullptr;
    return value;
}
struct Sample {
    unsigned count = 0;
    double sum = 0;
    std::chrono::steady_clock::time_point start;
};
std::mutex probe_mutex;
std::unordered_map<uint32_t, Sample> samples;
}
extern "C" void sub_82596750(PPCContext& ctx, uint8_t* base) {
    const auto object = ctx.r3.u32;
#if defined(__linux__)
    static const bool smooth = std::getenv("NIER_DT_SMOOTH") && std::atoi(std::getenv("NIER_DT_SMOOTH"));
    if (object == 0x85F505E0) {
        t_clock = smooth ? object : 0;
    }
#endif
    __imp__sub_82596750(ctx, base);
    t_clock = 0;
    if (!enabled()) return;
    const auto now = std::chrono::steady_clock::now();
    PPCRegister value{};
    value.u32 = REX_LOAD_U32(object + 88);
    std::lock_guard lock(probe_mutex);
    auto& sample = samples[object];
    if (sample.count == 0) sample.start = now;
    else sample.sum += value.f32;
    ++sample.count;
    if (sample.count <= 3 || sample.count % 300 == 0) {
        std::fprintf(stderr, "NIER_TIMING object=%08x samples=%u dt=%.9f sum=%.6f wall=%.6f\n",
                     object, sample.count, value.f32, sample.sum,
                     std::chrono::duration<double>(now-sample.start).count());
    }
}
extern "C" void sub_825611A0(PPCContext& ctx, uint8_t* base) {
    const uint32_t out = ctx.r3.u32;
    __imp__sub_825611A0(ctx, base);
    if (const uint32_t clock = t_clock) {
        t_clock = 0; // só a primeira leitura, a do próprio relógio
        const uint64_t value = smoothTicks(REX_LOAD_U64(clock + 80), REX_LOAD_U64(out));
        REX_STORE_U64(out, value);
    }
}
extern "C" void sub_8257AB30(PPCContext& ctx, uint8_t* base) {
    const auto start = std::chrono::steady_clock::now();
    __imp__sub_8257AB30(ctx, base);
    if (!enabled()) return;
    static thread_local unsigned calls = 0;
    if (++calls <= 3 || calls % 300 == 0)
        std::fprintf(stderr, "NIER_VBLANK calls=%u wait_ms=%.3f\n", calls,
            std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count());
}
