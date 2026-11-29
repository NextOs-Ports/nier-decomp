// Exercise the production blit, keep-copy and whole-FBO alias with 256 alpha
// values. This TU includes renderer internals rather than duplicating GLSL.
#ifndef NIER_RENDERER_TEST_SOURCE
#define NIER_RENDERER_TEST_SOURCE "../render/renderer.cpp"
#endif
#include NIER_RENDERER_TEST_SOURCE
namespace {
bool TestMaterialLoads() {
  using namespace nier::render;
  using namespace nier::d3d;
  static std::array<uint8_t, 256> memory{};
  auto original = g_mem;
  g_mem.virtualRead = [](uint32_t a,uint32_t n) -> const uint8_t* {
    return uint64_t(a)+n <= memory.size() ? memory.data()+a : nullptr;
  };
  memory[4+24+3] = 64;
  for (unsigned i=0; i<64; ++i) memory[64+i]=uint8_t(i+1);
  std::array<uint8_t,kStateSize> state{};
  LoadMaterialConstants(1,0,237,2,4,0);
  LoadMaterialConstants(1,0,238,1,4,2);
  LoadMaterialConstants(2,1,255,2,4,3);
  // A queued draw owns the observed bytes after an upload.
  memory[64]=255;
  ApplyMaterialConstants(1,state.data());
  auto index = [](uint32_t reg){ return kVertexConstants-kStateBegin+reg*16; };
  bool ok = state[index(237)]==1 && state[index(238)]==33 && state[index(511)]==0;
  EndMaterialPass(1);
  state.fill(0);
  ApplyMaterialConstants(1,state.data());
  ApplyMaterialConstants(2,state.data());
  ok = ok && state[index(237)]==0 && state[index(511)]==49 && state[index(511)+15]==64;
  EndMaterialPass(2);
  g_mem=original;
  return ok;
}
}
int main() {
  using namespace nier::render;
  if(!TestMaterialLoads())return 15;
  if(!CreatePbuffer() || !eglMakeCurrent(g_eglDisplay,g_eglSurface,g_eglSurface,g_eglContext))return 1;
  CreateBlit();
  GLint linked=0;glGetProgramiv(g_blitProgram,GL_LINK_STATUS,&linked);if(!linked)return 4;
  g_config.renderWidth=1280;g_config.renderHeight=720;
  CreateTarget(g_targets[256],256,8,false);
  std::vector<uint8_t> source(256*8*4),out(source.size());
  for(unsigned i=0;i<256*8;++i){source[i*4]=i&255;source[i*4+1]=(i*7)&255;source[i*4+2]=17;source[i*4+3]=i&255;}
  glBindTexture(GL_TEXTURE_2D,g_targets[256].texture);
  glTexSubImage2D(GL_TEXTURE_2D,0,0,0,256,8,GL_RGBA,GL_UNSIGNED_BYTE,source.data());InvalidateGl();
  Frame frame;frame.blob.resize(nier::d3d::kStateSize+24);
  auto put=[&](unsigned off,uint32_t v){v=__builtin_bswap32(v);std::memcpy(frame.blob.data()+off,&v,4);};
  put(nier::d3d::kSurfaceInfo-nier::d3d::kStateBegin,256);
  const auto fetch=nier::d3d::kStateSize;
  put(fetch,2);put(fetch+4,0x3000|nier::xenos::k8888);put(fetch+8,255|(7<<13));put(fetch+12,0x688<<1);put(fetch+20,1<<9);
  Cmd cmd;cmd.state=0;cmd.fetch=fetch;cmd.kind=Kind::Resolve;
  uint64_t keepKey=TexKey(nier::xenos::DecodeFetch(frame.blob.data()+fetch));g_frameSampled.insert(keepKey);
  glColorMask(GL_TRUE,GL_TRUE,GL_TRUE,GL_FALSE);glEnable(GL_BLEND);glBlendFunc(GL_ZERO,GL_ZERO);
  ReplayResolve(frame,cmd,false,true);
  glBindFramebuffer(GL_FRAMEBUFFER,g_resolved[keepKey].fbo);
  glReadPixels(0,0,256,8,GL_RGBA,GL_UNSIGNED_BYTE,out.data());
  if(out!=source){std::fprintf(stderr,"FAIL keep blit alpha first=%u middle=%u last=%u\n",out[3],out[515],out[1023]);return 5;}
  put(fetch+4,0x4000|nier::xenos::k8888);
  uint64_t aliasKey=TexKey(nier::xenos::DecodeFetch(frame.blob.data()+fetch));
  ReplayResolve(frame,cmd,false,false);
  glBindFramebuffer(GL_FRAMEBUFFER,g_resolved[aliasKey].fbo);
  glReadPixels(0,0,256,8,GL_RGBA,GL_UNSIGNED_BYTE,out.data());if(out!=source)return 6;
  // Presentation variant uses the production shader with flip=1 and opaque alpha.
  glBindFramebuffer(GL_FRAMEBUFFER,g_targets[256].fbo);
  glBindTexture(GL_TEXTURE_2D,g_resolved[aliasKey].texture);
  glUniform1f(g_blitFlip,1.0f);glDrawArrays(GL_TRIANGLE_STRIP,0,4);
  glReadPixels(0,0,256,8,GL_RGBA,GL_UNSIGNED_BYTE,out.data());
  for(unsigned i=0;i<256*8;++i){source[i*4+3]=255;if(std::memcmp(&out[4*i],&source[4*i],4))return 7;}
  for(unsigned size:{1u,2u,4u}) {
    CreateTarget(g_targets[256],size,size,false);
    std::vector<uint8_t> tiny(size*size*4),actual(tiny.size());
    for(unsigned i=0;i<size*size;++i){tiny[4*i]=17;tiny[4*i+1]=93;tiny[4*i+2]=147;tiny[4*i+3]=13+i*7;}
    glBindTexture(GL_TEXTURE_2D,g_targets[256].texture);
    glTexSubImage2D(GL_TEXTURE_2D,0,0,0,size,size,GL_RGBA,GL_UNSIGNED_BYTE,tiny.data());InvalidateGl();
    put(fetch+4,(0x8000+size*0x1000)|nier::xenos::k8888);put(fetch+8,(size-1)|((size-1)<<13));
    auto key=TexKey(nier::xenos::DecodeFetch(frame.blob.data()+fetch));g_frameSampled.insert(key);
    ReplayResolve(frame,cmd,false,true);
    if(!g_resolved[key].fbo)return 9;
    glBindFramebuffer(GL_FRAMEBUFFER,g_resolved[key].fbo);glReadPixels(0,0,size,size,GL_RGBA,GL_UNSIGNED_BYTE,actual.data());
    if(tiny!=actual)return 10;
    auto putf=[&](unsigned off,float f){uint32_t bits;std::memcpy(&bits,&f,4);put(off-nier::d3d::kStateBegin,bits);};
    putf(nier::d3d::kViewport,size*0.5f);putf(nier::d3d::kViewport+4,size*0.5f);
    putf(nier::d3d::kViewport+8,size*0.5f);putf(nier::d3d::kViewport+12,size*0.5f);
    GuestShader vs,ps;Cmd draw;draw.kind=Kind::Draw;draw.state=0;draw.vs=&vs;draw.ps=&ps;
    frame.cmds={draw,cmd};g_frames.store(1);PlanDirectPasses(frame);
    if(!g_resolveDirect[1]||g_redirects[0].skip||g_redirects[0].w!=int(size)||g_redirects[0].h!=int(size))return 11;
    frame.cmds[1].flags = 0x100;
    PlanDirectPasses(frame);
    if (g_resolveDirect[1] || g_resolveKeep[1] != 2) return 20;
  }
  // The village clears a shadow surface and resolves it before drawing any casters.
  // Exercise that order on a new target, with distinct rectangles for color and depth.
  put(nier::d3d::kSurfaceInfo - nier::d3d::kStateBegin, 32);
  Cmd clear{Kind::Resolve};
  clear.flags = 0x300;
  clear.argb = 0xff00ff00;
  clear.clearDepth = 0.25f;
  ReplayResolve(frame, clear, false);
  clear.hasRect = true;
  clear.rect[2] = clear.rect[3] = 4;
  clear.flags = 0x100;
  clear.argb = 0xffff0000;
  ReplayResolve(frame, clear, false);
  clear.flags = 0x200;
  clear.rect[0] = 4;
  clear.rect[2] = 8;
  clear.clearDepth = 0.75f;
  ReplayResolve(frame, clear, false);
  cmd.flags = 4;
  put(fetch + 4, 0x20000 | nier::xenos::k248);
  ReplayResolve(frame, cmd, false);
  Target& shadow = g_targets[32];
  if (!shadow.fbo || !shadow.depth || !shadow.pendingClears.empty()) return 12;
  BindFbo(shadow.fbo);
  auto matches = [&](int x, uint8_t red, uint8_t green) {
    uint8_t pixel[4]{};
    glReadPixels(x, shadow.h - 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    return pixel[0] == red && pixel[1] == green && pixel[2] == 0 && pixel[3] == 255;
  };
  if (!matches(1, 255, 0) || !matches(6, 0, 255)) return 13;
  // A white quad at depth 0.5 must pass only in the second rectangle (depth 0.75).
  glViewport(0, 0, shadow.w, shadow.h);
  glDepthRangef(0.0f, 1.0f);
  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_LESS);
  glDisable(GL_BLEND);
  UseProgram(g_blitProgram);
  BindTexture(0, White());
  glUniform4f(g_blitRect, 1, 1, 0, 0);
  glUniform1f(g_blitFlip, 0);
  glBindBuffer(GL_ARRAY_BUFFER, g_blitBuffer);
  SetAttribs(1);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  uint8_t inside[4]{};
  glReadPixels(6, shadow.h - 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, inside);
  if (!matches(1, 255, 0) || inside[0] != 255 || inside[1] != 255 || inside[2] != 255) return 14;
  // A resolved color image may move, but a color-only clear must not
  // exchange the depth surface underneath the next translucent pass.
  Cmd colorRead = cmd;
  colorRead.flags = 0;
  Cmd colorClear{Kind::Resolve};
  colorClear.flags = 0x100;
  frame.cmds = {colorRead, cmd, colorClear};
  PlanDirectPasses(frame);
  if (g_resolveKeep[0] != 2) return 16;
  frame.cmds[2].hasRect = true;
  PlanDirectPasses(frame);
  if (g_resolveKeep[0] != 1) return 17;
  colorRead.flags = 0x100;
  frame.cmds = {colorRead, cmd};
  PlanDirectPasses(frame);
  if (g_resolveKeep[0] != 2 || g_resolveDirect[0]) return 18;
  frame.cmds[0].flags |= 0x200;
  PlanDirectPasses(frame);
  if (g_resolveKeep[0] != 0) return 19;
  GLenum error=glGetError();
  eglMakeCurrent(g_eglDisplay,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
  eglDestroyContext(g_eglDisplay,g_eglContext);eglDestroySurface(g_eglDisplay,g_eglSurface);eglTerminate(g_eglDisplay);
  std::printf("%s 256 RGBA values: keep blit, FBO alias, opaque presentation, 1x1/2x2/4x4 resolve/planning, ordered color/depth clears before resolve; GL 0x%x\n",error?"FAIL":"PASS",error);
  return error?8:0;
}
