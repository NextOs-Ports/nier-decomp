// Entradas da thread de gravação (missão 300): dispositivo D3D, blocos de amostrador, shaders com
// constantes padrão, grupos de desenho e materiais, montados na área de teste.
#pragma once
static void gravacao_fixture(const std::string& kind, uint32_t addr, int i, std::mt19937_64& rng, PPCContext& in, std::vector<uint8_t>& s, std::vector<uint8_t>&) {
  auto put = [&](uint32_t a, uint32_t v) { v = __builtin_bswap32(v); std::memcpy(s.data() + (a - kScratch), &v, 4); };
  auto real = [&](uint32_t a, float f) { uint32_t v; std::memcpy(&v, &f, 4); put(a, v); };
  if (kind == "render_queue") {
    // Fila de 8259CCE8 em q: nós de 32 bytes ligados em ordem embaralhada, sentinela em q+32768.
    const uint32_t q = kScratch + 0x20000, head = q + 32768, boxes = kScratch + 0x10000;
    const uint32_t n = i % 8 ? 1 + rng() % (i % 5 ? 40 : 300) : rng() % 3;
    for (uint32_t k = 0; k <= 1024; ++k) { const uint32_t p = q + 32 * k; put(p, p); put(p + 4, p); put(p + 8, p); }
    std::vector<uint32_t> order(n); for (uint32_t k = 0; k < n; ++k) order[k] = q + 32 * k;
    if (i % 3) std::shuffle(order.begin(), order.end(), rng);
    uint32_t prev = head;
    for (uint32_t p : order) { put(prev, p); put(p + 4, prev); prev = p; }
    put(prev, head); put(head + 4, prev);
    for (uint32_t k = 0; k < n; ++k) {
      const uint32_t p = q + 32 * k, part = boxes + 0x100 * (rng() % 64), model = part + 0x40;
      real(p + 12, i % 4 ? float(int(rng() % 4001) - 2000) / 8.f : float(rng() % 4));
      if (i % 37 == 0 && rng() % 8 == 0) put(p + 12, 0x7FC00000);   // chave NaN: comparação desordenada
      put(p + 16, part); put(p + 20, part); put(p + 24, rng() % 2 ? boxes + 0x100 * uint32_t(rng() % 64) : 0); put(p + 28, uint32_t(rng()));
      put(part + 24, model);
      for (uint32_t c = 0; c < 3; ++c) { const float lo = float(int(rng() % 4001) - 2000) / 16.f; real(model + 32 + 4 * c, lo); real(model + 48 + 4 * c, lo + float(rng() % 1000) / 16.f); }
    }
    put(q + 32780, n); put(q + 32784, uint32_t(rng()));
    for (uint32_t m = 0; m < 3; ++m) for (uint32_t c = 0; c < 16; ++c) real(q + 32800 + 64 * m + 4 * c, i % 7 ? float(int(rng() % 513) - 256) / 128.f : (c % 5 == 0 ? 1.f : 0.f));
    real(q + 32992, float(rng() % 1000) / 100.f);
    if (addr == 0x8259CD20) {
      const uint32_t first = boxes + 0x8000, last = boxes + 0x8010;
      put(first + 4, n ? order[0] : head); put(last + 4, head);
      in.r3.u64 = head; in.r4.u64 = first; in.r5.u64 = last; in.r6.u64 = 0;
    } else {
      in.r3.u64 = q;
      if (addr == 0x8259C818) { in.r4.u64 = boxes; in.r5.u64 = uint32_t(rng()); in.r6.u64 = uint32_t(rng()); }
    }
    return;
  }
  if (kind != "draw_setup") return;
  const uint32_t dev = kScratch + 0x10000, obj = kScratch + 0x20000, free_ = kScratch + 0x60000;
  auto ref = [&]() -> uint32_t { return rng() % 3 ? free_ + uint32_t(rng() % 256) * 64 : 0; };
  // Dispositivo: filas com espaço (1 em 16 cheia), cercas às vezes ligadas, referências nulas ou válidas.
  put(dev + 48, kScratch + 0x68000); put(dev + 56, kScratch + 0x70000);
  put(dev + 10908, rng() % 3 ? 0 : uint32_t(rng())); put(dev + 10912, rng() % 4 ? ~0u : 0);
  put(dev + 13732, kScratch + 0x66000); put(dev + 13736, i % 16 ? kScratch + 0x67000 : kScratch + 0x65000);
  put(dev + 12924, uint32_t(rng() % 4)); put(dev + 13436, kScratch + 0x71000); put(dev + 13440, kScratch + 0x72000);
  for (uint32_t k = 0; k < 5; ++k) { put(dev + 12616 + 4 * k, ref()); put(dev + 12904 + 4 * k, ref()); }
  for (uint32_t k = 0; k < 4; ++k) put(dev + 12868 + 4 * k, ref());
  put(dev + 12612, ref());
  for (uint32_t k = 0; k < 18; ++k) put(dev + (3159 + k) * 4, ref());
  for (uint32_t k = 0; k < 32; ++k) put(dev + (3180 + k) * 4, ref());
  if (i % 2) for (uint32_t k = 0; k < 12; ++k) put(dev + 4 * k, 0);
  for (uint32_t k = 0; k < 8; ++k) { put(dev + 468 + 4 * k, kFakeFn + 4 * (k + 3)); put(dev + 64 + 4 * k, kFakeFn + 4 * (k + 20)); }
  auto sampler = [&](uint32_t b) {
    for (uint32_t k = 0; k < 13; ++k) put(b + 4 * k, rng() % 3 ? uint32_t(rng() % 8) : uint32_t(rng()));
    put(b + 40, uint32_t(rng() % 17)); real(b + 44, float(int(rng() % 4001) - 2000) / 64.f);
    if (i % 23 == 0) put(b + 44, uint32_t(rng()));
    const uint32_t n = rng() % 4; put(b + 52, n);
    for (uint32_t k = 0; k < n; ++k) { put(b + 56 + 8 * k, 4 * uint32_t(rng() % 8)); put(b + 60 + 8 * k, uint32_t(rng())); }
  };
  auto shader = [&](uint32_t sh, uint32_t head) {
    const uint32_t block = sh + head + 64; uint32_t p = block + 20;
    put(sh, rng() % 2 ? ~0u : uint32_t(rng())); put(sh + head + 20, rng() % 7 ? 64 : 0);
    if (rng() % 2) { put(block + 8, 0); put(block + 12, 0); }
    for (uint32_t n = rng() % 3; n; --n) { put(p, 0x00010001u + uint32_t(rng() % 9)); p += 8; }
    put(p, 0); p += 4;
    for (uint32_t n = rng() % 4; n; --n) { const uint32_t c = 1 + rng() % (n == 1 ? 60 : 12); put(p, (uint32_t(rng() % 1500) * 4 << 16) | c); p += 4 + 4 * c; }
    if (rng() % 8) { put(p, 0); p += 4; }
    for (uint32_t n = rng() % 4; n; --n) { const uint32_t c = 1 + rng() % 8; put(p, (uint32_t(rng() % 1500) * 4 << 16) | 2 * c); p += 4 + 8 * c; }
    if (rng() % 2) { put(p, 0); p += 4; }
    put(block + 16, rng() % 9 ? p - block - 20 : 4 * uint32_t(rng() % 4));
  };
  auto group = [&](uint32_t g) {
    put(g, free_); put(g + 28, 16 * uint32_t(rng() % 64));
    const bool same = rng() % 4;   // passos iguais aos da declaração: o desenho não refaz o vertex fetch
    const uint32_t n = rng() % 4; put(g + 32, n);
    for (uint32_t k = 0; k < n; ++k) {
      put(g + 36 + 16 * k, uint32_t(rng() % 4)); put(g + 40 + 16 * k, uint32_t(rng() % 4096));
      put(g + 44 + 16 * k, rng() % 6 ? 64 * uint32_t(rng() % 256) : 0u - free_); { const uint32_t w = rng() % 33; put(g + 48 + 16 * k, 4 * w); if (same) std::memset(s.data() + (dev + 12008 - kScratch), int(w), 4); }
    }
    put(g + 24, rng() % 2 ? 64 * uint32_t(rng() % 256) : ~0u);
    put(g + 8, 1 + uint32_t(rng() % 6)); put(g + 12, uint32_t(rng() % 4096)); put(g + 16, 3 * uint32_t(1 + rng() % 400)); put(g + 20, uint32_t(rng() % 4096));
  };
  const uint32_t sh0 = obj + 0x1000, sh1 = obj + 0x3000;
  if (addr == 0x8258B850 || addr == 0x825FA150) {
    if (rng() % 4) { put(dev + 12872, 0); put(dev + 12868, 0); }
    if (rng() % 4) for (uint32_t k = 0; k < 12; ++k) put(dev + 4 * k, 0);
  }
  if (addr == 0x8256C5E8) { in.r3.u64 = dev; in.r4.u64 = obj; }
  else if (addr == 0x8256CC08) in.r3.u64 = dev;
  else if (addr == 0x8258B960) { sampler(obj); in.r3.u64 = obj; in.r4.u64 = dev; in.r5.u64 = rng() % 32; }
  else if (addr == 0x8256C6E0) { in.r3.u64 = dev; in.r4.u64 = rng() % 18; in.r5.u64 = ref(); in.r6.u64 = rng() % 65536; in.r7.u64 = rng() % 260; in.r8.u64 = rng(); }
  else if (addr == 0x8256C800) { in.r3.u64 = dev; in.r4.u64 = ref(); }
  else if (addr == 0x82570568) { shader(sh0, 40); in.r3.u64 = dev; in.r4.u64 = i % 8 ? sh0 : 0; }
  else if (addr == 0x82570728) { shader(sh0, 872); in.r3.u64 = dev; in.r4.u64 = i % 8 ? sh0 : 0; }
  else if (addr == 0x8258B850) { group(obj); in.r3.u64 = obj; in.r4.u64 = dev; }
  else if (addr == 0x825FA150) { group(obj); put(obj + 0x800 + 20, i % 8 ? obj : 0); in.r3.u64 = obj + 0x800; in.r4.u64 = dev; }
  else if (addr == 0x825FA2A0) {
    const uint32_t now = obj, old = obj + 0x100, pass = obj + 0x200, before = obj + 0x300, extra = obj + 0x400;
    shader(sh0, 872); shader(sh1, 40);
    put(extra, uint32_t(rng() % 4));
    for (uint32_t k = 0; k < 4; ++k) { put(extra + 4 + 8 * k, 4 * uint32_t(rng() % 8)); put(extra + 8 + 8 * k, uint32_t(rng())); }
    const uint32_t v[3] = {rng() % 5 ? sh0 : 0, rng() % 5 ? sh1 : 0, rng() % 3 ? extra : 0};
    for (uint32_t k = 0; k < 3; ++k) { put(pass + 36 + 4 * k, v[k]); put(before + 36 + 4 * k, rng() % 2 ? v[k] : 0); }
    put(now + 8, pass); put(old + 8, before);
    for (uint32_t k = 0; k < 4; ++k) {
      const uint32_t t = obj + 0x500 + 0x40 * k, list = obj + 0x600 + 0x80 * k, n = rng() % 4;
      const uint32_t where = rng() % 5 ? t : 0;
      put(now + 12 + 4 * k, where); put(old + 12 + 4 * k, rng() % 2 ? where : 0);
      if (k == 0 || k == 2) {
        put(t, list); put(t + 4, n);
        for (uint32_t e = 0; e < 3; ++e) { put(list + 20 * e + 8, free_ + 64 * uint32_t(rng() % 256)); put(list + 20 * e + 12, uint32_t(rng() % 256)); put(list + 20 * e + 16, uint32_t(1 + rng() % 16)); }
      } else {
        put(t + 4, list); put(t + 8, n);
        for (uint32_t e = 0; e < 3; ++e) { const uint32_t b = obj + 0x900 + 0x80 * (3 * (k >> 1) + e); sampler(b); put(list + 24 * e + 12, ref()); put(list + 24 * e + 16, b); put(list + 24 * e + 20, uint32_t(rng() % (k == 1 ? 8 : 16))); }
      }
    }
    in.r3.u64 = now; in.r4.u64 = dev; in.r5.u64 = i % 6 ? old : 0;
  }
}
