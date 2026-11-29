// The guest mixes 256 samples per hardware packet at 48 kHz. SDL may consume
// multiple packets in one callback. Space guest requests so the decoder can
// fill the following packet while the host still has queued audio.
#include <rex/hook.h>
#include <rex/ppc/func.h>

#include <atomic>
#include <cerrno>
#include <cstdlib>
#if defined(__linux__)
#include <ctime>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

REX_EXTERN(__imp__sub_824B5F80);
REX_EXTERN(__imp__sub_824F4520);
extern "C" void nier_native_sub_824B5F80(PPCContext &, uint8_t *) __attribute__((weak));
extern "C" void nier_native_sub_824F4520(PPCContext &, uint8_t *) __attribute__((weak));

// Papel da thread para thread_policy.cpp: quem mixa o som.
std::atomic<int> nier_mixer_tid{0};

namespace {
#if defined(__linux__)
int setting(const char *name, long low, long high) {
    const char *raw = std::getenv(name);
    if (!raw)
        return 0;
    char *end;
    const long value = std::strtol(raw, &end, 10);
    return end != raw && !*end && value >= low && value <= high ? int(value) : 0;
}
int64_t monotonicNs() {
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return int64_t(t.tv_sec) * 1000000000 + t.tv_nsec;
}
void paceOutput() {
    static const int64_t spacing = int64_t(setting("NIER_AUDIO_PACKET_US", 0, 5200)) * 1000;
    if (!spacing)
        return;
    static thread_local int64_t previous = 0;
    const int64_t deadline = previous + spacing;
    int64_t now = monotonicNs();
    if (now < deadline) {
        const timespec target{time_t(deadline / 1000000000), long(deadline % 1000000000)};
        while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &target, nullptr) == EINTR) {
        }
        now = monotonicNs();
    }
    previous = now;
}
void configureMixer() {
    static thread_local const bool configured = [] {
        nier_mixer_tid = int(syscall(SYS_gettid));
        const int requested = setting("NIER_AUDIO_MIX_NICE", -12, 0);
        if (requested && getpriority(PRIO_PROCESS, 0) > requested)
            setpriority(PRIO_PROCESS, 0, requested);
        return true;
    }();
    (void)configured;
}
#endif
} // namespace

REX_HOOK_RAW(sub_824B5F80) {
#if defined(__linux__)
    paceOutput();
#endif
    if (nier_native_sub_824B5F80)
        nier_native_sub_824B5F80(ctx, base);
    else
        __imp__sub_824B5F80(ctx, base);
}

REX_HOOK_RAW(sub_824F4520) {
#if defined(__linux__)
    configureMixer();
#endif
    if (nier_native_sub_824F4520)
        nier_native_sub_824F4520(ctx, base);
    else
        __imp__sub_824F4520(ctx, base);
}
