#pragma once
#include <SDL3/SDL.h>
#include <mutex>
#include <cstdio>
#include <unordered_map>
extern "C" void nxgl_restore_display() __attribute__((weak));
extern "C" bool nier_toggle_shadows() __attribute__((weak));  // renderizador: liga/desliga as sombras e devolve o novo estado  // definido pelo nxgl no build Vulkan

// SDL events are observed without taking input away from the runtime.
class NierLifecycle {
 public:
  void Start() { SDL_AddEventWatch(&Watch, this); }
  void Stop() { SDL_RemoveEventWatch(&Watch, this); }
 private:
  std::mutex mutex_;
  std::unordered_map<SDL_JoystickID, unsigned> buttons_;
  static bool SDLCALL Watch(void* userdata, SDL_Event* event) {
    auto& self = *static_cast<NierLifecycle*>(userdata);
    if (event->type == SDL_EVENT_GAMEPAD_REMOVED) {
      std::lock_guard lock(self.mutex_);
      self.buttons_.erase(event->gdevice.which);
      return true;
    }
    if (event->type != SDL_EVENT_GAMEPAD_BUTTON_DOWN && event->type != SDL_EVENT_GAMEPAD_BUTTON_UP)
      return true;
    unsigned bit = event->gbutton.button == SDL_GAMEPAD_BUTTON_BACK ? 1u :
                   event->gbutton.button == SDL_GAMEPAD_BUTTON_START ? 2u :
                   event->gbutton.button == SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER ? 4u : 0u;
    if (!bit) return true;
    bool quit, shadows;
    {
      std::lock_guard lock(self.mutex_);
      auto& state = self.buttons_[event->gbutton.which];
      if (event->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) state |= bit;
      else state &= ~bit;
      quit = (state & 3) == 3;
      shadows = state == 5 && event->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN;
    }
    // SELECT+R1: sombras ligadas ou desligadas (desligadas rendem FPS). A escolha fica gravada para a próxima abertura.
    if (shadows && nier_toggle_shadows) {
      const bool on = nier_toggle_shadows();
      std::fprintf(stderr, "NIER_INPUT SELECT_R1 sombras=%d\n", int(on));
      if (on) { if (FILE* f = std::fopen("sombras.on", "w")) std::fclose(f); }
      else std::remove("sombras.on");
    }
    if (quit) {
      std::fprintf(stderr, "NIER_INPUT SELECT_START joystick=%u immediate quit\n", event->gbutton.which);
      // Aquário (Vulkan/nxgl): devolve a tela do menu já aqui; a saída do runtime não passa pelo atexit da ponte
      if (nxgl_restore_display) nxgl_restore_display();
      SDL_Event close{};
      close.type = SDL_EVENT_QUIT;
      SDL_PushEvent(&close);
    }
    return true;
  }
};
