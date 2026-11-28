// Conversão do ESSL 1.00 gerado pelo tradutor Xenos (renderizador GLES2) para GLSL de Vulkan (#version 310 es).
//
// O tradutor e as variantes do renderer (gamma, HDR8, sem alpha-test...) continuam gerando o mesmo ESSL; esta
// camada só troca a interface:
//   - uniformes soltos (VC/PC, B<n>, alphaFunc, alphaRef, wideScale, nx_size<n>, nx_depth<n>, nx_hdr*) viram um
//     bloco std140 por estágio (VS: set 0 binding 0, PS: set 0 binding 1), com os deslocamentos devolvidos aqui;
//   - sampler2D T<n> vira combinado em set 1 binding <n> (slot de fetch do Xenos);
//   - attribute a<n> -> location n; varying v<n> -> location n;
//   - texture2D* -> texture*; gl_FragColor -> saída location 0;
//   - profundidade: o tradutor escreve z do GL (2z-w); no Vulkan a faixa é 0..1 como no D3D: volta a z.
// A precisão mediump fica (RelaxedPrecision no SPIR-V = FP16 na Mali-G31 onde o driver aceitar).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace nier::render::vk {

enum class Stage { Vertex, Fragment };

struct UniformSlot {
  std::string name;
  uint32_t offset = 0;   // bytes no bloco std140
  uint32_t count = 1;    // elementos (arrays de vec4)
  uint32_t components = 1;
  bool isInt = false;    // int/bool: escrever como int32
};

struct Converted {
  bool ok = false;
  std::string source;               // GLSL 310 es para o glslang (regras de Vulkan)
  std::string error;
  std::vector<UniformSlot> uniforms;
  uint32_t uniformBytes = 0;        // tamanho do bloco (múltiplo de 16)
  uint32_t samplerMask = 0;         // bit n = T<n> usado
  uint32_t inputMask = 0;           // VS: a<n>
  uint32_t varyingMask = 0;         // v<n>
  const UniformSlot* Find(const char* name) const;
};

Converted ConvertEssl(const std::string& essl, Stage stage);

}  // namespace nier::render::vk
