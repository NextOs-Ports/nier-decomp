#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace nier::render::gamma_image {
// The fetch returns a 10-bit linear value for each 8-bit gamma channel.
inline uint32_t Linear10(uint32_t x) {
  const uint32_t slope = x < 64 ? 1 : x < 96 ? 2 : x < 192 ? 4 : 8;
  const uint32_t intercept = x < 64 ? 0 : x < 96 ? 64 : x < 192 ? 256 : 1024;
  const uint32_t v = x * slope - intercept;
  return v + ((v * slope) >> 10);
}

inline const std::array<uint16_t, 256>& LinearTable() {
  static const auto table = [] {
    std::array<uint16_t, 256> result{};
    for (unsigned i = 0; i < result.size(); ++i) result[i] = uint16_t(Linear10(i));
    return result;
  }();
  return table;
}

inline bool Opaque(const std::vector<uint8_t>& rgba) {
  for (size_t i = 3; i < rgba.size(); i += 4) if (rgba[i] != 255) return false;
  return true;
}

// Vulkan A2B10G10R10 stores R in the low ten bits. Textures with varying alpha
// use RGBA16_UNORM so their original eight-bit alpha survives sampling.
inline void Encode(const uint8_t* rgba, size_t count, bool packed, std::vector<uint8_t>& out) {
  const auto& lut = LinearTable();
  out.resize(count * (packed ? 4 : 8));
  for (size_t i = 0; i < count; ++i) {
    const uint8_t* p = rgba + 4*i;
    if (packed) {
      const uint32_t value = lut[p[0]] | (uint32_t(lut[p[1]]) << 10) |
                             (uint32_t(lut[p[2]]) << 20) | 0xc0000000u;
      std::memcpy(out.data() + 4*i, &value, 4);
    } else {
      uint16_t value[4];
      for (unsigned c = 0; c < 3; ++c) value[c] = uint16_t((lut[p[c]] * 65535u + 511u) / 1023u);
      value[3] = uint16_t(p[3] * 257u);
      std::memcpy(out.data() + 8*i, value, 8);
    }
  }
}

// The old backend generated the RGBA8 mip chain first and decoded each level.
// For power-of-two images this is a 2x2 box filter in the encoded domain.
inline void Downsample(uint8_t* rgba, unsigned w, unsigned h) {
  const unsigned nw = w > 1 ? w/2 : 1, nh = h > 1 ? h/2 : 1;
  for (unsigned y = 0; y < nh; ++y) {
    const unsigned y0 = 2*y, y1 = h > 1 ? y0 + 1 : y0;
    for (unsigned x = 0; x < nw; ++x) {
      const unsigned x0 = 2*x, x1 = w > 1 ? x0 + 1 : x0;
      for (unsigned c = 0; c < 4; ++c) {
        const unsigned sum = rgba[4*(y0*w+x0)+c] + rgba[4*(y0*w+x1)+c] +
                             rgba[4*(y1*w+x0)+c] + rgba[4*(y1*w+x1)+c];
        rgba[4*(y*nw+x)+c] = uint8_t((sum+2)/4);
      }
    }
  }
}
}  // namespace nier::render::gamma_image
