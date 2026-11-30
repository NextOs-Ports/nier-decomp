// NieR/NextOS: zona de endereços JIT da Mali com 2 GB. A libMali r37p0 pede 1 GB e usa blocos fixos de 368, 80 e 8 MB
// (até 4 + 4 + 16 = 1,92 GB): na vila a zona enche e o kernel recusa blocos; num caso raro o quadro nunca termina e o
// jogo congela com o som tocando. São endereços, não RAM: o limite físico continua o que a libMali pediu.
// Se o kernel não aceitar, vale o pedido original. NIER_JIT_VA_MB=0 desliga. Carregada por LD_PRELOAD no lançador.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

typedef int (*ioctl_fn)(int, unsigned long, ...);
static ioctl_fn real;
__attribute__((constructor)) static void acha(void) { real = (ioctl_fn)dlsym(RTLD_NEXT, "ioctl"); }

int ioctl(int fd, unsigned long req, ...) {
    va_list a;
    va_start(a, req);
    void *p = va_arg(a, void *);
    va_end(a);
    if (!real) acha();
    if (req == 0x4018800eul && p) {  // KBASE_IOCTL_MEM_JIT_INIT: va_pages, max/trim/grupo, phys_pages
        const char *e = getenv("NIER_JIT_VA_MB");
        uint64_t *v = p, antes = v[0], quer = (uint64_t)(e ? atoi(e) : 2048) * 256;
        if (quer > antes) {
            v[0] = quer;
            int r = real(fd, req, p);
            fprintf(stderr, "[nier-jit] zona %llu -> %llu MB: %s\n", (unsigned long long)(antes / 256),
                    (unsigned long long)(quer / 256), r ? "recusada, uso o original" : "ok");
            if (!r) return r;
            v[0] = antes;
        }
    }
    return real(fd, req, p);
}
