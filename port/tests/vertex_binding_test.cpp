// Feed a synthetic XDK 9328 declaration to the same binder used by the port.
#include "../render/shader_runtime.cpp"
#include <array>
#include <cstdio>

namespace {
std::array<uint8_t, 16384> memory{};
const uint8_t* read_guest(uint32_t address, uint32_t size) {
  return uint64_t(address)+size <= memory.size() ? memory.data()+address : nullptr;
}
void put(uint32_t address, uint32_t value) {
  memory[address] = uint8_t(value >> 24); memory[address+1] = uint8_t(value >> 16);
  memory[address+2] = uint8_t(value >> 8); memory[address+3] = uint8_t(value);
}
}
int main() {
  using namespace nier::render;
  constexpr uint32_t program=0x1000, section=0x2000, decl=0x3000, slot=2;
  std::array<uint8_t,16> strides{}; strides[0]=7; strides[9]=6;
  put(program + 0x368 + 4, 0x1000);
  put(section+24,3); put(section+28,1); put(section+48,slot | (5u<<12));
  put(program+68,0x00084000); put(program+72,0x688); put(program+76,0);
  put(decl+24,1); put(decl+52,(9u<<16)|16); put(decl+56,(0x688u<<10)|0x40|32);
  memory[decl+61]=5;
  std::vector<uint32_t> words(9,0xaaaaaaaa);
  BindVertexFetches(read_guest,program,decl,section,strides.data(),words);
  if (words[5]!=0xaaaaaaaa || (words[7]>>16 & 63)!=32 || words[8]!=(4u<<8|6)) return 1;
  if ((words[7]&0xfff)!=(1u | (3u<<6) | (2u<<9))) return 2;
  if (((words[6]>>20)&31)*3+((words[6]>>25)&3)!=86) return 3;
  memory[decl+61]=3;
  BindVertexFetches(read_guest,program,decl,section,strides.data(),words);
  if ((words[7]>>16 & 63)!=6 || (words[7]&0xfff)!=(4u|(4u<<3)|(4u<<6)|(5u<<9)) || words[8]!=7) return 4;
  std::puts("PASS variable patch prefix, stale physical words, stream 9, 16-bit swizzle and missing semantic");
}
