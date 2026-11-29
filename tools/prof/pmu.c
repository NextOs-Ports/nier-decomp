// pmu.c: conta eventos da PMU ARMv8 numa thread (TID) por N segundos, sem perf no aparelho.
// uso: pmu TID SEGUNDOS [evento_hex ...]   (padrão: ciclos, instruções, faltas L1I/L1D/L2D, faltas de TLB, desvios)
// Cada evento abre sozinho; o kernel multiplexa e o valor sai escalado por tempo_ligado/tempo_rodando.
// Só lê contadores: não muda relógio, prioridade nem nada do jogo.
#define _GNU_SOURCE
#include <linux/perf_event.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <unistd.h>

static const struct { unsigned code; const char *name; } known[] = {
    {0x11, "ciclos"},        {0x08, "instrucoes"},   {0x01, "L1I_falta"},  {0x14, "L1I_acesso"},
    {0x02, "L1I_TLB_falta"}, {0x03, "L1D_falta"},    {0x04, "L1D_acesso"}, {0x05, "L1D_TLB_falta"},
    {0x16, "L2D_acesso"},    {0x17, "L2D_falta"},    {0x10, "desvio_erro"}, {0x12, "desvios"},
    {0x13, "mem_acesso"},    {0x2D, "L2D_TLB_falta"}, {0x2F, "L2D_TLB"},   {0x34, "DTLB_walk"},
    {0x35, "ITLB_walk"},
};
static const char *nameOf(unsigned c) {
    for (size_t i = 0; i < sizeof known / sizeof *known; ++i)
        if (known[i].code == c) return known[i].name;
    return "?";
}
int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "uso: %s TID SEGUNDOS [evento_hex ...]\n", argv[0]); return 2; }
    const int tid = atoi(argv[1]); const int secs = atoi(argv[2]);
    unsigned ev[32]; int n = 0;
    if (argc > 3) for (int i = 3; i < argc && n < 32; ++i) ev[n++] = (unsigned)strtoul(argv[i], 0, 16);
    else { unsigned d[] = {0x11, 0x08, 0x01, 0x02, 0x03, 0x05, 0x17, 0x10, 0x14, 0x04, 0x16}; n = sizeof d / sizeof *d; memcpy(ev, d, sizeof d); }
    int fd[32];
    for (int i = 0; i < n; ++i) {
        struct perf_event_attr a; memset(&a, 0, sizeof a);
        a.size = sizeof a; a.type = PERF_TYPE_RAW; a.config = ev[i]; a.disabled = 1; a.exclude_kernel = 0;
        a.read_format = PERF_FORMAT_TOTAL_TIME_ENABLED | PERF_FORMAT_TOTAL_TIME_RUNNING;
        fd[i] = (int)syscall(SYS_perf_event_open, &a, tid, -1, -1, 0);
        if (fd[i] < 0) { fprintf(stderr, "evento %#x (%s): ", ev[i], nameOf(ev[i])); perror("perf_event_open"); }
    }
    for (int i = 0; i < n; ++i) if (fd[i] >= 0) ioctl(fd[i], PERF_EVENT_IOC_ENABLE, 0);
    sleep(secs);
    for (int i = 0; i < n; ++i) if (fd[i] >= 0) ioctl(fd[i], PERF_EVENT_IOC_DISABLE, 0);
    for (int i = 0; i < n; ++i) {
        if (fd[i] < 0) continue;
        uint64_t v[3] = {0, 0, 0};
        if (read(fd[i], v, sizeof v) != sizeof v) continue;
        const double scaled = v[2] ? (double)v[0] * (double)v[1] / (double)v[2] : 0;
        printf("%#04x %-14s %16.0f  (rodou %.0f%%)\n", ev[i], nameOf(ev[i]), scaled, v[1] ? 100.0 * v[2] / v[1] : 0);
    }
    return 0;
}
