// NieR/NextOS: saída estéreo com ganho e limitador. O driver do runtime entrega 5.1; o PulseAudio limitava cada canal
// em s16 antes de misturar. Aqui a mesma mistura (1 / 0,5 / 0,1111, dividida pela soma) sai em float, com ganho, e
// só então passa por um limitador com 64 amostras (1,3 ms) de antecipação. Carregada por LD_PRELOAD no lançador.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct { int format, channels, freq; } Spec;
typedef struct SDL_AudioStream SDL_AudioStream;
typedef void (*Callback)(void *, SDL_AudioStream *, int, int);
enum { F32 = 0x8120, BLOCK = 64, FRAMES = 256 };

static Callback user_callback;
static SDL_AudioStream *stereo;
static unsigned device;
static float gain = 2.f, held[BLOCK * 2], need = 1.f, level = 1.f;

static void *next(const char *name) {
    void *p = dlsym(RTLD_NEXT, name);
    if (!p) abort();
    return p;
}
static void forward(void *data, SDL_AudioStream *s, int more, int total) { user_callback(data, s, more * 3, total * 3); }

// O nível no fim de cada bloco nunca passa do exigido por ele nem pelo seguinte; a rampa linear fica abaixo dos dois.
static void limit(const float *in, float *out) {
    float mix[BLOCK * 2], peak = 0;
    for (int i = 0; i < BLOCK; ++i) {
        const float *c = in + i * 6;
        const float mid = .5f * c[2];
        const float l = (c[0] + mid + c[4] / 9.f) * gain, r = (c[1] + mid + c[5] / 9.f) * gain;
        mix[i * 2] = l, mix[i * 2 + 1] = r;
        peak = fmaxf(peak, fmaxf(fabsf(l), fabsf(r)));
    }
    const float coming = peak > .97f ? .97f / peak : 1.f;
    float target = level + (1.f - level) * .0066f; // volta em ~200 ms
    target = fminf(target, fminf(need, coming));
    for (int i = 0; i < BLOCK; ++i) {
        const float g = level + (target - level) * (float)(i + 1) / BLOCK;
        for (int c = 0; c < 2; ++c) out[i * 2 + c] = fmaxf(-1.f, fminf(1.f, held[i * 2 + c] * g));
    }
    memcpy(held, mix, sizeof held);
    need = coming;
    level = target;
}

SDL_AudioStream *SDL_OpenAudioDeviceStream(unsigned id, const Spec *spec, Callback cb, void *data) {
    SDL_AudioStream *(*open)(unsigned, const Spec *, Callback, void *) = next("SDL_OpenAudioDeviceStream");
    if (stereo || !cb || !spec || spec->channels != 6 || spec->format != F32) return open(id, spec, cb, data);
    const char *e = getenv("NIER_AUDIO_GAIN");
    const float v = e ? strtof(e, NULL) : 0;
    if (v >= .1f && v <= 8.f) gain = v;
    gain *= 2.8183829f / (1.f + .5f + 1.f / 9.f); // volume que já era usado (+9 dB) e a norma da mistura
    Spec two = *spec;
    two.channels = 2;
    user_callback = cb;
    SDL_AudioStream *s = open(id, &two, forward, data);
    if (s) {
        unsigned (*get)(SDL_AudioStream *) = next("SDL_GetAudioStreamDevice");
        device = get(s);
        stereo = s;
    }
    return s;
}
bool SDL_GetAudioDeviceFormat(unsigned id, Spec *spec, int *frames) {
    bool (*get)(unsigned, Spec *, int *) = next("SDL_GetAudioDeviceFormat");
    const bool ok = get(id, spec, frames);
    if (ok && spec && stereo && id == device) spec->channels = 6; // o driver do runtime continua em 5.1
    return ok;
}
bool SDL_PutAudioStreamData(SDL_AudioStream *s, const void *buf, int len) {
    static bool (*put)(SDL_AudioStream *, const void *, int);
    if (!put) put = next("SDL_PutAudioStreamData");
    if (s != stereo || !s || len != FRAMES * 6 * (int)sizeof(float)) return put(s, buf, len);
    float out[FRAMES * 2];
    for (int i = 0; i < FRAMES; i += BLOCK) limit((const float *)buf + i * 6, out + i * 2);
    return put(s, out, sizeof out);
}
