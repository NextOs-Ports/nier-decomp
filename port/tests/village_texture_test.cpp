// Validate the guest BC mip tail and the two native gamma storage formats.
#include "../render/xenos_texture.h"
#include "../render/xenos_gamma_image.h"
#include <array>
#include <cstdio>

int main() {
  using namespace nier;
  xenos::TextureFetch t;
  t.width = t.height = 512;
  t.dimension = 1;
  t.mipBase = 0x200000;
  t.tiled = t.packedMips = true;
  t.maxMip = 9;
  t.format = xenos::kDXT1;
  xenos::MipRegion m[13];
  constexpr unsigned offsets[] = {0,32768,40960,49152,57344,57344,57344,57344,57344};
  constexpr unsigned xs[] = {0,0,0,0,4,2,1,0,0}, ys[] = {0,0,0,0,0,0,0,2,1};
  if (xenos::SquareBcMips(t,m) != 9) return 1;
  for (unsigned k=0; k<9; ++k) {
    if (m[k].fetch.base != t.mipBase + offsets[k] || m[k].x != xs[k] || m[k].y != ys[k] ||
        m[k].fetch.width != (256u >> k) || m[k].fetch.height != (256u >> k)) return 2;
  }
  t.format = xenos::kDXT5;
  t.maxMip = 3;
  if (xenos::SquareBcMips(t,m) != 3 || m[2].fetch.base != t.mipBase + 81920) return 3;
  t.mipBase = 0;
  if (xenos::SquareBcMips(t,m)) return 4;
  using namespace render::gamma_image;
  const uint8_t ramp[] = {0,32,64,96,128,192,255};
  const uint32_t linear[] = {0,32,64,128,257,516,1023};
  std::vector<uint8_t> pixels, output;
  for (uint8_t value : ramp) pixels.insert(pixels.end(), {value,value,value,255});
  if (!Opaque(pixels)) return 5;
  Encode(pixels.data(),7,true,output);
  for (unsigned i=0; i<7; ++i) {
    uint32_t v; std::memcpy(&v,output.data()+i*4,4);
    if ((v&1023)!=linear[i] || ((v>>10)&1023)!=linear[i] || ((v>>20)&1023)!=linear[i] || v>>30!=3) return 6;
    pixels[4*i+3] = ramp[i];
  }
  if (Opaque(pixels)) return 7;
  Encode(pixels.data(),7,false,output);
  for (unsigned i=0; i<7; ++i) {
    uint16_t v[4]; std::memcpy(v,output.data()+8*i,8);
    if (v[3]!=ramp[i]*257 || v[0]!=(linear[i]*65535+511)/1023) return 8;
  }
  std::array<uint8_t,16> square{0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15};
  Downsample(square.data(),2,2);
  if (square[0]!=6 || square[1]!=7 || square[2]!=8 || square[3]!=9) return 9;
  // CTX1 endpoint words are 0xC81E and 0x32AE; exercise all four selectors.
  const uint8_t ctxBlock[] = {30,200,174,50,0xE4,0x1B,0x4E,0xB1};
  const uint8_t expected[][2] = {{200,30},{50,174},{150,78},{100,126}};
  uint8_t decoded[16][4];
  xenos::DecodeCtx1(ctxBlock, decoded);
  for (unsigned i = 0; i < 16; ++i) {
    const unsigned index = (ctxBlock[4 + i / 4] >> (2 * (i % 4))) & 3;
    if (decoded[i][0] != expected[index][0] || decoded[i][1] != expected[index][1] ||
        decoded[i][2] != 0 || decoded[i][3] != 255) return 10;
  }
  std::vector<uint8_t> normal;
  for (const auto& texel : decoded) normal.insert(normal.end(),texel,texel+4);
  xenos::PackCtx1RG(normal);
  if (normal.size()!=32) return 11;
  for (unsigned i=0; i<16; ++i)
    for (unsigned c=0; c<2; ++c) if (normal[2*i+c]!=decoded[i][c]) return 12;
  t.format=xenos::kCTX1; t.mipBase=0x200000; t.maxMip=9;
  if (xenos::SquareBcMips(t,m)!=9) return 13;
  for (unsigned i=0; i<9; ++i)
    if (m[i].fetch.base!=t.mipBase+offsets[i] || m[i].x!=xs[i] || m[i].y!=ys[i]) return 14;
  std::puts("PASS square BC mip addresses, packed tail, native RGB10/RGBA16, alpha and CTX1 endpoint channels");
}
