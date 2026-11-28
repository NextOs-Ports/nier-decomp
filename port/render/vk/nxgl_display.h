// nxgl: saída de tela. No Aquário (NXGL_DISPLAY_DRM) é a ponte DRM/dma-heap (nxgl_display_drm.cpp); no PC não há tela
// (o quadro padrão fica numa imagem própria e a prova é a captura).
#pragma once

#include <vulkan/vulkan.h>

#include <cstdint>

namespace nxgl::display {
#ifdef NXGL_DISPLAY_DRM
bool Wanted();                                   // /dev/dri/card0 e dma-heap presentes (NXGL_DISPLAY=0 desliga)
void Acquire();                                  // DRM master ANTES de criar a instância Vulkan
const char* const* DeviceExtensions(uint32_t& n);
bool Create(VkPhysicalDevice phys, VkDevice dev, VkQueue queue, uint32_t w, uint32_t h);
bool Active();
uint32_t Width();
uint32_t Height();
VkImage Next(uint32_t& index);                   // próximo buffer de tela livre (espera a troca se preciso)
void Present(uint32_t index);                    // depois do envio do quadro: troca de tela na thread própria
void Restore();                                  // devolve a tela do menu
void SetInterval(int vblanks);                   // vblanks por quadro pedidos pelo jogo (ritmo da troca)
#else
inline bool Wanted() { return false; }
inline void Acquire() {}
inline const char* const* DeviceExtensions(uint32_t& n) { n = 0; return nullptr; }
inline bool Create(VkPhysicalDevice, VkDevice, VkQueue, uint32_t, uint32_t) { return false; }
inline bool Active() { return false; }
inline uint32_t Width() { return 0; }
inline uint32_t Height() { return 0; }
inline VkImage Next(uint32_t&) { return VK_NULL_HANDLE; }
inline void Present(uint32_t) {}
inline void Restore() {}
inline void SetInterval(int) {}
#endif
}  // namespace nxgl::display
