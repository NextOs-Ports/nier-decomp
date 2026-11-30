// nxgl: apresentação no Aquário (Mali-G31 sem superfície WSI utilizável).
//
// Mesma técnica da ponte do USF4/Sonic (NextOs-Ports/vulkan-aquario, plume_nextos_bridge): o DRM vira "master" antes do
// driver Vulkan abrir /dev/dri/card0; buffers do dma-heap do fabricante são importados no DRM (scanout) e no Vulkan
// (dma_buf, modificador LINEAR); a troca de quadro é drmModeSetPlane numa thread própria (bloqueia até o vblank), para a
// thread de render seguir gravando o próximo quadro. O modo de vídeo da TV nunca é alterado: o plano amplia 1280x720
// para o modo atual. Nunca buffer "dumb" exportado (derruba o kernel do S4 ao liberar).
#include "gpu_watchdog.h"
#include "nxgl_display.h"

#include <cerrno>
#include <csignal>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <atomic>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include <linux/dma-heap.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <drm_fourcc.h>

#include <dlfcn.h>

// libdrm por dlopen: o lld recusa a libdrm.so do sysroot ("version definition index 0") e o binário não precisa dela no PC.
namespace {
#define NXGL_DRM_FUNCS(X) X(drmSetClientCap) X(drmSetMaster) X(drmModeGetResources) X(drmModeGetConnector) X(drmModeGetEncoder) \
  X(drmModeFreeEncoder) X(drmModeFreeConnector) X(drmModeFreeResources) X(drmModeGetCrtc) X(drmModeFreeCrtc) \
  X(drmModeGetPlaneResources) X(drmModeGetPlane) X(drmModeObjectGetProperties) X(drmModeGetProperty) X(drmModeFreeProperty) \
  X(drmModeFreeObjectProperties) X(drmModeFreePlane) X(drmModeFreePlaneResources) X(drmPrimeFDToHandle) X(drmModeAddFB2) X(drmModeSetPlane)
#define NXGL_DRM_PTR(f) decltype(&::f) p_##f = nullptr;
NXGL_DRM_FUNCS(NXGL_DRM_PTR)
bool LoadDrm() {
  static int state = 0;
  if (state) return state > 0;
  void* h = dlopen("libdrm.so.2", RTLD_NOW | RTLD_LOCAL);
  if (!h) h = dlopen("libdrm.so", RTLD_NOW | RTLD_LOCAL);
  if (!h) { std::fprintf(stderr, "[nxgl-tela] libdrm: %s\n", dlerror()); state = -1; return false; }
  bool ok = true;
#define NXGL_DRM_LOAD(f) p_##f = reinterpret_cast<decltype(&::f)>(dlsym(h, #f)); ok = ok && p_##f;
  NXGL_DRM_FUNCS(NXGL_DRM_LOAD)
  state = ok ? 1 : -1;
  if (!ok) std::fprintf(stderr, "[nxgl-tela] libdrm sem alguma função\n");
  return ok;
}
}  // namespace
#define drmSetClientCap p_drmSetClientCap
#define drmSetMaster p_drmSetMaster
#define drmModeGetResources p_drmModeGetResources
#define drmModeGetConnector p_drmModeGetConnector
#define drmModeGetEncoder p_drmModeGetEncoder
#define drmModeFreeEncoder p_drmModeFreeEncoder
#define drmModeFreeConnector p_drmModeFreeConnector
#define drmModeFreeResources p_drmModeFreeResources
#define drmModeGetCrtc p_drmModeGetCrtc
#define drmModeFreeCrtc p_drmModeFreeCrtc
#define drmModeGetPlaneResources p_drmModeGetPlaneResources
#define drmModeGetPlane p_drmModeGetPlane
#define drmModeObjectGetProperties p_drmModeObjectGetProperties
#define drmModeGetProperty p_drmModeGetProperty
#define drmModeFreeProperty p_drmModeFreeProperty
#define drmModeFreeObjectProperties p_drmModeFreeObjectProperties
#define drmModeFreePlane p_drmModeFreePlane
#define drmModeFreePlaneResources p_drmModeFreePlaneResources
#define drmPrimeFDToHandle p_drmPrimeFDToHandle
#define drmModeAddFB2 p_drmModeAddFB2
#define drmModeSetPlane p_drmModeSetPlane

namespace nxgl::display {
namespace {

const char* const kExtensions[] = {
    VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME,
    VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME,
    VK_EXT_IMAGE_DRM_FORMAT_MODIFIER_EXTENSION_NAME,
};

struct Buffer { int dmaFd = -1; uint32_t gem = 0, fb = 0; VkImage image = VK_NULL_HANDLE; VkDeviceMemory memory = VK_NULL_HANDLE; VkFence done = VK_NULL_HANDLE; double tSubmit = 0; };

int g_fd = -1;
bool g_active = false;
VkDevice g_dev = VK_NULL_HANDLE;
VkQueue g_queue = VK_NULL_HANDLE;
uint32_t g_crtc = 0, g_plane = 0, g_oldFb = 0, g_oldW = 1280, g_oldH = 720, g_dispW = 0, g_dispH = 0, g_w = 1280, g_h = 720;
std::vector<Buffer> g_buf;
uint32_t g_next = 0;
std::thread g_flipThread;
std::mutex g_mu;
std::condition_variable g_cv;
std::deque<uint32_t> g_queueFlips;
bool g_busy = false, g_stop = false;
uint64_t g_frames = 0, g_statFrames = 0;
double g_statStart = 0, g_flipTime = 0;

double Now() { timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return double(ts.tv_sec) + ts.tv_nsec * 1e-9; }

std::atomic<int> g_interval{1};  // vblanks por quadro pedidos pelo jogo (1 = 60 qps, 2 = 30 qps)
double g_lastFlipEnd = 0;

// Sem prazo próprio: voltar antes da GPU terminar punha na tela (e reescrevia a cerca de) um buffer ainda em uso. Quem
// encerra uma espera sem fim é o vigia.
void WaitDone(uint32_t i, GpuWatchdog::Place place) {
  GpuWatchdog::Guard guard(Watchdog(), place, place == GpuWatchdog::kFlip ? "troca de tela" : "buffer de tela");
  vkWaitForFences(g_dev, 1, &g_buf[i].done, VK_TRUE, UINT64_MAX);
}

void DoFlip(uint32_t i) {
  WaitDone(i, GpuWatchdog::kFlip);
  // De quem é o atraso: intervalo entre envios (CPU: jogo + replay) e tempo do envio até a GPU terminar o quadro.
  static double prevSubmit = 0, latSum = 0, latMax = 0, gapMax = 0; static unsigned latN = 0, lateCpu = 0, lateGpu = 0;
  const double tDone = Now(), lat = (tDone - g_buf[i].tSubmit) * 1000.0, gap = prevSubmit > 0 ? (g_buf[i].tSubmit - prevSubmit) * 1000.0 : 0;
  prevSubmit = g_buf[i].tSubmit; latSum += lat; ++latN; latMax = std::max(latMax, lat); gapMax = std::max(gapMax, gap);
  // Ritmo: nunca trocar antes do intervalo do jogo desde a última troca (sem isso um quadro adiantado saía no vblank
  // seguinte: 17 ms depois de um de 50 ms = tranco). Dorme até perto do vblank certo; o SetPlane espera o vblank.
  static const bool noPacing = std::getenv("NXGL_NO_PACING") != nullptr;
  if (!noPacing && g_lastFlipEnd > 0) {
    const double minGap = g_interval.load() / 60.0 - 0.006;
    const double wait = g_lastFlipEnd + minGap - Now();
    if (wait > 0) { timespec ts{time_t(wait), long((wait - double(time_t(wait))) * 1e9)}; nanosleep(&ts, nullptr); }
  }
  double t0 = Now();
  if (!g_statStart) g_statStart = t0;
  static const bool headless = std::getenv("NXVK_HEADLESS") && std::getenv("NXVK_HEADLESS")[0] == '1';
  if (headless) {
    // laboratório: não toca o plano; espera a próxima fronteira de 60 Hz como o SetPlane faria
    static double base = 0; if (!base) base = t0;
    double next = base + (double(uint64_t((t0 - base) * 60.0)) + 1.0) / 60.0, wait = next - Now();
    if (wait > 0) { timespec ts{time_t(wait), long((wait - double(time_t(wait))) * 1e9)}; nanosleep(&ts, nullptr); }
  } else if (drmModeSetPlane(g_fd, g_plane, g_crtc, g_buf[i].fb, 0, 0, 0, g_dispW, g_dispH, 0, 0, g_w << 16, g_h << 16) != 0) {
    static bool said = false; if (!said) { said = true; std::fprintf(stderr, "[nxgl-tela] drmModeSetPlane: %s\n", std::strerror(errno)); }
  }
  double t1 = Now();
  g_lastFlipEnd = t1;
  ++g_frames; ++g_statFrames; g_flipTime += t1 - t0;
  // travadinhas: intervalo entre trocas de tela (a 30 qps o normal é 33 ms; > 50 ms = quadro perdido que se nota)
  static double lastFlip = 0, worst = 0; static unsigned hitches = 0, big = 0;
  static FILE* timingFile = [] {
    const char* path = std::getenv("NIER_FRAME_TIMES");
    FILE* f = path && *path ? std::fopen(path, "w") : nullptr;
    if (f) std::fputs("frame,flip_s,interval_ms,submit_interval_ms,ready_ms\n",f);
    return f;
  }();
  if (timingFile && lastFlip > 0) {
    std::fprintf(timingFile,"%llu,%.6f,%.3f,%.3f,%.3f\n",
                 static_cast<unsigned long long>(g_frames),t1,(t1-lastFlip)*1000.,gap,lat);
    if ((g_frames & 63) == 0) std::fflush(timingFile);
  }
  if (lastFlip > 0) { double dt = (t1 - lastFlip) * 1000.0; worst = std::max(worst, dt); if (dt > 50.0) { ++hitches; if (gap > 40.0) ++lateCpu; else ++lateGpu; } if (dt > 100.0) ++big; }
  lastFlip = t1;
  if (t1 - g_statStart >= 5.0) {
    std::fprintf(stderr, "[nxgl-tela] %.1f qps na tela (%llu quadros, troca %.1f ms) pior intervalo %.0f ms, >50 ms: %u, >100 ms: %u | atraso CPU %u GPU %u; envio->pronto %.1f (max %.0f) ms; entre envios max %.0f ms\n", g_statFrames / (t1 - g_statStart), (unsigned long long)g_frames, g_flipTime / g_statFrames * 1000.0, worst, hitches, big, lateCpu, lateGpu, latN ? latSum / latN : 0.0, latMax, gapMax);
    latSum = latMax = gapMax = 0; latN = lateCpu = lateGpu = 0;
    g_statFrames = 0; g_flipTime = 0; g_statStart = t1; worst = 0; hitches = 0; big = 0;
  }
}

void FlipLoop() {
  for (;;) {
    uint32_t i;
    {
      std::unique_lock lk(g_mu);
      g_cv.wait(lk, [] { return g_stop || !g_queueFlips.empty(); });
      if (g_stop) return;
      i = g_queueFlips.front(); g_queueFlips.pop_front(); g_busy = true;
    }
    DoFlip(i);
    { std::lock_guard lk(g_mu); g_busy = false; }
    g_cv.notify_all();
  }
}

void RestoreAtExit() { Restore(); }
// Corte por tempo (SIGTERM do timeout do lançador) ou Ctrl+C: devolve a tela do menu antes de morrer, senão o plano
// fica apontando para um buffer liberado e o ES volta com a TV preta.
void OnSignal(int sig) { Restore(); std::signal(sig, SIG_DFL); std::raise(sig); }

}  // namespace

bool Wanted() {
  const char* e = std::getenv("NXGL_DISPLAY");
  if (e && !std::strcmp(e, "0")) return false;
  return access("/dev/dri/card0", F_OK) == 0 && access(std::getenv("NXVK_HEAP") ? std::getenv("NXVK_HEAP") : "/dev/dma_heap/heap-gfx", F_OK) == 0;
}

void Acquire() {
  if (g_fd >= 0 || !LoadDrm()) return;
  g_fd = open("/dev/dri/card0", O_RDWR | O_CLOEXEC);
  if (g_fd < 0) { std::fprintf(stderr, "[nxgl-tela] /dev/dri/card0: %s\n", std::strerror(errno)); return; }
  drmSetClientCap(g_fd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1);
  if (drmSetMaster(g_fd) != 0) std::fprintf(stderr, "[nxgl-tela] drmSetMaster: %s (as trocas podem falhar)\n", std::strerror(errno));
}

const char* const* DeviceExtensions(uint32_t& n) { n = uint32_t(sizeof kExtensions / sizeof kExtensions[0]); return kExtensions; }

bool Create(VkPhysicalDevice, VkDevice dev, VkQueue queue, uint32_t w, uint32_t h) {
  Acquire();
  if (g_fd < 0) return false;
  g_dev = dev; g_queue = queue;
  g_w = w; g_h = h;  // buffers de tela do tamanho do quadro apresentado: o plano amplia para a TV de graça
  if (const char* w = std::getenv("NXVK_WIDTH")) g_w = uint32_t(std::atoi(w));
  if (const char* h = std::getenv("NXVK_HEIGHT")) g_h = uint32_t(std::atoi(h));
  if (g_w < 640 || g_h < 360) { g_w = 1280; g_h = 720; }
  drmModeRes* res = drmModeGetResources(g_fd);
  if (!res) { std::fprintf(stderr, "[nxgl-tela] sem recursos DRM\n"); return false; }
  for (int i = 0; i < res->count_connectors && !g_crtc; ++i) {
    drmModeConnector* c = drmModeGetConnector(g_fd, res->connectors[i]);
    if (!c) continue;
    if (c->connection == DRM_MODE_CONNECTED && c->encoder_id) { drmModeEncoder* e = drmModeGetEncoder(g_fd, c->encoder_id); if (e) { g_crtc = e->crtc_id; drmModeFreeEncoder(e); } }
    drmModeFreeConnector(c);
  }
  uint32_t crtcMask = 0;
  for (int i = 0; i < res->count_crtcs; ++i) if (res->crtcs[i] == g_crtc) crtcMask = 1u << i;
  drmModeFreeResources(res);
  if (!g_crtc) { std::fprintf(stderr, "[nxgl-tela] nenhum CRTC ativo\n"); return false; }
  drmModeCrtc* crtc = drmModeGetCrtc(g_fd, g_crtc);
  g_dispW = crtc->mode.hdisplay; g_dispH = crtc->mode.vdisplay;
  drmModeFreeCrtc(crtc);
  uint32_t primary = 0, compatible = 0;
  drmModePlaneRes* pr = drmModeGetPlaneResources(g_fd);
  for (uint32_t i = 0; pr && i < pr->count_planes && !g_plane; ++i) {
    drmModePlane* p = drmModeGetPlane(g_fd, pr->planes[i]);
    if (!p) continue;
    if (p->crtc_id == g_crtc && p->fb_id) { g_plane = p->plane_id; g_oldFb = p->fb_id; }
    else if (p->possible_crtcs & crtcMask) {
      if (!compatible) compatible = p->plane_id;
      drmModeObjectProperties* props = drmModeObjectGetProperties(g_fd, p->plane_id, DRM_MODE_OBJECT_PLANE);
      for (uint32_t j = 0; props && j < props->count_props && !primary; ++j) {
        drmModePropertyRes* prop = drmModeGetProperty(g_fd, props->props[j]);
        if (prop) { if (!std::strcmp(prop->name, "type") && props->prop_values[j] == DRM_PLANE_TYPE_PRIMARY) primary = p->plane_id; drmModeFreeProperty(prop); }
      }
      if (props) drmModeFreeObjectProperties(props);
    }
    drmModeFreePlane(p);
  }
  if (pr) drmModeFreePlaneResources(pr);
  if (!g_plane) g_plane = primary ? primary : compatible;
  if (!g_plane) { std::fprintf(stderr, "[nxgl-tela] nenhum plano utilizável\n"); return false; }
  if (FILE* vs = std::fopen("/sys/class/graphics/fb0/virtual_size", "r")) {
    unsigned vw = 0, vh = 0;
    if (std::fscanf(vs, "%u,%u", &vw, &vh) == 2 && vw && vh > 1) { g_oldW = vw; g_oldH = vh / 2; }
    std::fclose(vs);
  }
  const char* heapPath = std::getenv("NXVK_HEAP") ? std::getenv("NXVK_HEAP") : "/dev/dma_heap/heap-gfx";
  int heap = open(heapPath, O_RDWR | O_CLOEXEC);
  if (heap < 0) { std::fprintf(stderr, "[nxgl-tela] %s: %s\n", heapPath, std::strerror(errno)); return false; }
  auto getFdProps = reinterpret_cast<PFN_vkGetMemoryFdPropertiesKHR>(vkGetDeviceProcAddr(dev, "vkGetMemoryFdPropertiesKHR"));
  const uint32_t pitch = g_w * 4;
  const uint64_t size = (uint64_t(pitch) * g_h + 4095) & ~4095ull;
  g_buf.resize(std::getenv("NXGL_BUFFERS") ? size_t(std::clamp(std::atoi(std::getenv("NXGL_BUFFERS")), 3, 5)) : 3);
  for (auto& b : g_buf) {
    dma_heap_allocation_data a{}; a.len = size; a.fd_flags = O_RDWR | O_CLOEXEC;
    if (ioctl(heap, DMA_HEAP_IOCTL_ALLOC, &a) != 0) { std::fprintf(stderr, "[nxgl-tela] DMA_HEAP_IOCTL_ALLOC: %s\n", std::strerror(errno)); close(heap); return false; }
    b.dmaFd = int(a.fd);
    if (drmPrimeFDToHandle(g_fd, b.dmaFd, &b.gem) != 0) { std::fprintf(stderr, "[nxgl-tela] drmPrimeFDToHandle: %s\n", std::strerror(errno)); close(heap); return false; }
    uint32_t handles[4] = {b.gem}, pitches[4] = {pitch}, offsets[4] = {0};
    if (drmModeAddFB2(g_fd, g_w, g_h, DRM_FORMAT_XRGB8888, handles, pitches, offsets, &b.fb, 0) != 0) { std::fprintf(stderr, "[nxgl-tela] drmModeAddFB2: %s\n", std::strerror(errno)); close(heap); return false; }
    VkSubresourceLayout plane{}; plane.rowPitch = pitch;
    VkImageDrmFormatModifierExplicitCreateInfoEXT mod{VK_STRUCTURE_TYPE_IMAGE_DRM_FORMAT_MODIFIER_EXPLICIT_CREATE_INFO_EXT};
    mod.drmFormatModifier = DRM_FORMAT_MOD_LINEAR; mod.drmFormatModifierPlaneCount = 1; mod.pPlaneLayouts = &plane;
    VkExternalMemoryImageCreateInfo ext{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
    ext.pNext = &mod; ext.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT;
    VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ii.pNext = &ext; ii.imageType = VK_IMAGE_TYPE_2D; ii.format = VK_FORMAT_B8G8R8A8_UNORM; ii.extent = {g_w, g_h, 1};
    ii.mipLevels = 1; ii.arrayLayers = 1; ii.samples = VK_SAMPLE_COUNT_1_BIT; ii.tiling = VK_IMAGE_TILING_DRM_FORMAT_MODIFIER_EXT;
    ii.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT; ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(dev, &ii, nullptr, &b.image) != VK_SUCCESS) { std::fprintf(stderr, "[nxgl-tela] vkCreateImage (dma_buf) falhou\n"); close(heap); return false; }
    VkMemoryFdPropertiesKHR fp{VK_STRUCTURE_TYPE_MEMORY_FD_PROPERTIES_KHR};
    if (!getFdProps || getFdProps(dev, VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT, b.dmaFd, &fp) != VK_SUCCESS) { std::fprintf(stderr, "[nxgl-tela] vkGetMemoryFdPropertiesKHR falhou\n"); close(heap); return false; }
    uint32_t type = 0; while (type < 32 && !((fp.memoryTypeBits >> type) & 1)) ++type;
    VkMemoryDedicatedAllocateInfo ded{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO}; ded.image = b.image;
    VkImportMemoryFdInfoKHR imp{VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR}; imp.pNext = &ded; imp.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_DMA_BUF_BIT_EXT; imp.fd = dup(b.dmaFd);
    VkMemoryAllocateInfo ma{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; ma.pNext = &imp; ma.allocationSize = size; ma.memoryTypeIndex = type;
    if (vkAllocateMemory(dev, &ma, nullptr, &b.memory) != VK_SUCCESS) { close(imp.fd); std::fprintf(stderr, "[nxgl-tela] vkAllocateMemory (import) falhou\n"); close(heap); return false; }
    if (vkBindImageMemory(dev, b.image, b.memory, 0) != VK_SUCCESS) { close(heap); return false; }
    VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO}; fi.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    vkCreateFence(dev, &fi, nullptr, &b.done);
  }
  close(heap);
  g_stop = false;
  g_flipThread = std::thread(FlipLoop);
  std::atexit(RestoreAtExit);
  std::signal(SIGTERM, OnSignal);
  std::signal(SIGINT, OnSignal);
  g_active = true;
  std::fprintf(stderr, "[nxgl-tela] %zu buffers %ux%u -> tela %ux%u (plano %u, crtc %u)\n", g_buf.size(), g_w, g_h, g_dispW, g_dispH, g_plane, g_crtc);
  return true;
}

bool Active() { return g_active; }
void SetInterval(int vblanks) { g_interval.store(std::clamp(vblanks, 1, 4)); }
uint32_t Width() { return g_w; }
uint32_t Height() { return g_h; }

VkImage Next(uint32_t& index) {
  index = g_next; g_next = (g_next + 1) % uint32_t(g_buf.size());
  // três buffers: um na tela, um na fila da troca, um sendo desenhado
  std::unique_lock lk(g_mu);
  g_cv.wait(lk, [] { return g_queueFlips.size() + (g_busy ? 1 : 0) <= g_buf.size() - 3 + 1; });
  lk.unlock();
  WaitDone(index, GpuWatchdog::kRender);
  return g_buf[index].image;
}

void Present(uint32_t index) {
  // cerca do buffer: envio vazio depois do quadro (a fila executa em ordem)
  vkResetFences(g_dev, 1, &g_buf[index].done);
  VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  vkQueueSubmit(g_queue, 1, &si, g_buf[index].done);
  g_buf[index].tSubmit = Now();
  { std::lock_guard lk(g_mu); g_queueFlips.push_back(index); }
  g_cv.notify_all();
}

void Restore() {
  if (g_fd < 0 || !g_plane || !g_oldFb) return;
  drmModeSetPlane(g_fd, g_plane, g_crtc, g_oldFb, 0, 0, 0, g_dispW, g_dispH, 0, 0, g_oldW << 16, g_oldH << 16);
}

}  // namespace nxgl::display
