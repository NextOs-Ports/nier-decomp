// nxgl: o subconjunto de GLES2 (+EGL) que o renderizador do NieR usa, implementado sobre Vulkan.
//
// Incluído pelo renderer.cpp no lugar de <GLES2/gl2.h>/<EGL/egl.h> quando NIER_RENDER_VULKAN está definido. A lógica
// do renderizador (passes, Resolve, exposição, skinning, cortes) fica idêntica à do GLES2; só o driver por baixo muda.
// Tudo roda na thread de render (dona do "contexto"), como no GL.
//
// Modelo: cada FBO ligado vira um passe; os comandos do passe são gravados numa lista própria e codificados no Vulkan
// quando o passe fecha (assim load/store das cores e da profundidade são decididos com o passe inteiro conhecido:
// limpar no início = loadOp CLEAR; profundidade descartada = storeOp DONT_CARE). Pipelines por estado em cache;
// uniformes num anel por quadro com deslocamento dinâmico; texturas com upload antes do quadro quando possível.
#pragma once
#include <vector>
namespace nier::xenos { struct MipPixels; }

#define GL_GLES_PROTOTYPES 0
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#define EGL_EGL_PROTOTYPES 0
#include <EGL/egl.h>

#include <cstdint>
#include <functional>

#ifndef GL_HALF_FLOAT_OES
#define GL_HALF_FLOAT_OES 0x8D61
#endif

extern "C" {
// GLES2
void nxglActiveTexture(GLenum texture);
void nxglAttachShader(GLuint program, GLuint shader);
void nxglBindAttribLocation(GLuint program, GLuint index, const GLchar* name);
void nxglBindBuffer(GLenum target, GLuint buffer);
void nxglBindFramebuffer(GLenum target, GLuint framebuffer);
void nxglBindRenderbuffer(GLenum target, GLuint renderbuffer);
void nxglBindTexture(GLenum target, GLuint texture);
void nxglBlendEquationSeparate(GLenum modeRGB, GLenum modeAlpha);
void nxglBlendFuncSeparate(GLenum sfactorRGB, GLenum dfactorRGB, GLenum sfactorAlpha, GLenum dfactorAlpha);
void nxglBufferData(GLenum target, GLsizeiptr size, const void* data, GLenum usage);
void nxglBufferSubData(GLenum target, GLintptr offset, GLsizeiptr size, const void* data);
GLenum nxglCheckFramebufferStatus(GLenum target);
void nxglClear(GLbitfield mask);
void nxglClearColor(GLfloat red, GLfloat green, GLfloat blue, GLfloat alpha);
void nxglClearDepthf(GLfloat d);
void nxglColorMask(GLboolean red, GLboolean green, GLboolean blue, GLboolean alpha);
void nxglCompileShader(GLuint shader);
void nxglCopyTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLint x, GLint y, GLsizei width, GLsizei height);
GLuint nxglCreateProgram(void);
GLuint nxglCreateShader(GLenum type);
void nxglCullFace(GLenum mode);
void nxglDeleteBuffers(GLsizei n, const GLuint* buffers);
void nxglDeleteFramebuffers(GLsizei n, const GLuint* framebuffers);
void nxglDeleteProgram(GLuint program);
void nxglDeleteRenderbuffers(GLsizei n, const GLuint* renderbuffers);
void nxglDeleteShader(GLuint shader);
void nxglDeleteTextures(GLsizei n, const GLuint* textures);
void nxglDepthFunc(GLenum func);
void nxglDepthMask(GLboolean flag);
void nxglDepthRangef(GLfloat n, GLfloat f);
void nxglDisable(GLenum cap);
void nxglDisableVertexAttribArray(GLuint index);
void nxglDiscardFramebufferEXT(GLenum target, GLsizei numAttachments, const GLenum* attachments);
void nxglDrawArrays(GLenum mode, GLint first, GLsizei count);
void nxglDrawElements(GLenum mode, GLsizei count, GLenum type, const void* indices);
void nxglEnable(GLenum cap);
void nxglEnableVertexAttribArray(GLuint index);
void nxglFinish(void);
void nxglFramebufferRenderbuffer(GLenum target, GLenum attachment, GLenum renderbuffertarget, GLuint renderbuffer);
void nxglFramebufferTexture2D(GLenum target, GLenum attachment, GLenum textarget, GLuint texture, GLint level);
void nxglFrontFace(GLenum mode);
void nxglGenBuffers(GLsizei n, GLuint* buffers);
void nxglGenerateMipmap(GLenum target);
void nxglGenFramebuffers(GLsizei n, GLuint* framebuffers);
void nxglGenRenderbuffers(GLsizei n, GLuint* renderbuffers);
void nxglGenTextures(GLsizei n, GLuint* textures);
void nxglGetActiveUniform(GLuint program, GLuint index, GLsizei bufSize, GLsizei* length, GLint* size, GLenum* type, GLchar* name);
GLenum nxglGetError(void);
void nxglGetIntegerv(GLenum pname, GLint* data);
void nxglGetProgramInfoLog(GLuint program, GLsizei bufSize, GLsizei* length, GLchar* infoLog);
void nxglGetProgramiv(GLuint program, GLenum pname, GLint* params);
void nxglGetShaderInfoLog(GLuint shader, GLsizei bufSize, GLsizei* length, GLchar* infoLog);
void nxglGetShaderiv(GLuint shader, GLenum pname, GLint* params);
const GLubyte* nxglGetString(GLenum name);
GLint nxglGetUniformLocation(GLuint program, const GLchar* name);
void nxglLinkProgram(GLuint program);
void nxglPixelStorei(GLenum pname, GLint param);
void nxglReadPixels(GLint x, GLint y, GLsizei width, GLsizei height, GLenum format, GLenum type, void* pixels);
void nxglRenderbufferStorage(GLenum target, GLenum internalformat, GLsizei width, GLsizei height);
void nxglScissor(GLint x, GLint y, GLsizei width, GLsizei height);
void nxglShaderSource(GLuint shader, GLsizei count, const GLchar* const* string, const GLint* length);
void nxglTexImage2D(GLenum target, GLint level, GLint internalformat, GLsizei width, GLsizei height, GLint border, GLenum format, GLenum type, const void* pixels);
void nxglTexParameteri(GLenum target, GLenum pname, GLint param);
void nxglTexSubImage2D(GLenum target, GLint level, GLint xoffset, GLint yoffset, GLsizei width, GLsizei height, GLenum format, GLenum type, const void* pixels);
void nxglUniform1f(GLint location, GLfloat v0);
void nxglUniform1i(GLint location, GLint v0);
void nxglUniform2f(GLint location, GLfloat v0, GLfloat v1);
void nxglUniform4f(GLint location, GLfloat v0, GLfloat v1, GLfloat v2, GLfloat v3);
void nxglUniform4fv(GLint location, GLsizei count, const GLfloat* value);
void nxglUseProgram(GLuint program);
void nxglVertexAttribPointer(GLuint index, GLint size, GLenum type, GLboolean normalized, GLsizei stride, const void* pointer);
void nxglViewport(GLint x, GLint y, GLsizei width, GLsizei height);

// EGL (só o caminho "pbuffer": o quadro padrão é uma imagem própria; a tela vem da ponte de apresentação)
EGLDisplay nxeglGetDisplay(EGLNativeDisplayType display_id);
EGLBoolean nxeglInitialize(EGLDisplay dpy, EGLint* major, EGLint* minor);
EGLBoolean nxeglBindAPI(EGLenum api);
EGLBoolean nxeglChooseConfig(EGLDisplay dpy, const EGLint* attrib_list, EGLConfig* configs, EGLint config_size, EGLint* num_config);
EGLSurface nxeglCreatePbufferSurface(EGLDisplay dpy, EGLConfig config, const EGLint* attrib_list);
EGLContext nxeglCreateContext(EGLDisplay dpy, EGLConfig config, EGLContext share_context, const EGLint* attrib_list);
EGLBoolean nxeglMakeCurrent(EGLDisplay dpy, EGLSurface draw, EGLSurface read, EGLContext ctx);
EGLBoolean nxeglSwapBuffers(EGLDisplay dpy, EGLSurface surface);
EGLint nxeglGetError(void);
__eglMustCastToProperFunctionPointerType nxeglGetProcAddress(const char* procname);
}

namespace nxgl {
// Medidas do driver (por janela de log do renderizador).
struct Stats {
  uint64_t passes = 0, draws = 0, pipelinesCreated = 0, descriptorSets = 0, uniformBytes = 0, uploadBytes = 0;
  uint64_t readbacks = 0, submits = 0, depthElided = 0, loadsElided = 0, prepassDraws = 0;
  double gpuWaitMs = 0;  // espera de cerca (quadro em voo / readback)
};
Stats TakeStats();
double PipelineCreateMs();
uint64_t QueueSubmits();
const char* DeviceName();
void PresentSize(int& w, int& h);
// Aquário: mostra esta textura (alvo interno, de cima para baixo) direto no buffer de tela com uma cópia, sem o passe de
// apresentação do renderer. Falso = sem tela (PC) ou NXGL_PRESENT_PASS=1: o renderer apresenta como no GLES.
bool PresentDirect(GLuint texture);
void SetSwapInterval(int vblanks);  // intervalo de apresentação do jogo (1 = 60 qps, 2 = 30 qps): ritmo da troca de tela
// Cobertura (consulta de oclusão): desenhos gravados com etiqueta 0..15 somam as amostras que passaram; o valor
// chega alguns quadros depois (-1 = ainda nenhum). Usado para decidir partículas em meia resolução.
void SetCoverageTag(int tag);
int64_t Coverage(int tag);
// Consulta de oclusão por caixa: os desenhos seguintes contam para este id; resultado (visível?) 2 quadros depois.
void SetOcclusionId(int id);
void TakeOcclusion(std::vector<std::pair<int, bool>>& out);
// Cópia da textura com a gama do Xenos já decodificada nos canais de `mask` (bit 0 = R ... 3 = A), feita na GPU e
// guardada até a origem mudar. 0 = não disponível (o renderer mantém a gama no shader).
bool SupportsNormalRG8();
bool UploadLinearRgb(GLuint texture, unsigned width, unsigned height, std::vector<uint8_t>& rgba, bool mips, const std::vector<nier::xenos::MipPixels>& authored);
GLuint GammaTexture(GLuint texture, uint32_t mask);  // quadro padrão (o renderer apresenta nele): 640x360 na Mali, 1280x720 no PC
// glReadPixels sem esperar a GPU: copia (RGBA8) do FBO ligado e chama `done` na thread de render quando o quadro dessa
// cópia terminar na GPU (1-2 quadros depois). Para leituras que toleram atraso (exposição automática).
void ReadPixelsAsync(int x, int y, int w, int h, std::function<void(const uint8_t*)> done);
}  // namespace nxgl

#define glActiveTexture nxglActiveTexture
#define glAttachShader nxglAttachShader
#define glBindAttribLocation nxglBindAttribLocation
#define glBindBuffer nxglBindBuffer
#define glBindFramebuffer nxglBindFramebuffer
#define glBindRenderbuffer nxglBindRenderbuffer
#define glBindTexture nxglBindTexture
#define glBlendEquationSeparate nxglBlendEquationSeparate
#define glBlendFuncSeparate nxglBlendFuncSeparate
#define glBufferData nxglBufferData
#define glBufferSubData nxglBufferSubData
#define glCheckFramebufferStatus nxglCheckFramebufferStatus
#define glClear nxglClear
#define glClearColor nxglClearColor
#define glClearDepthf nxglClearDepthf
#define glColorMask nxglColorMask
#define glCompileShader nxglCompileShader
#define glCopyTexSubImage2D nxglCopyTexSubImage2D
#define glCreateProgram nxglCreateProgram
#define glCreateShader nxglCreateShader
#define glCullFace nxglCullFace
#define glDeleteBuffers nxglDeleteBuffers
#define glDeleteFramebuffers nxglDeleteFramebuffers
#define glDeleteProgram nxglDeleteProgram
#define glDeleteRenderbuffers nxglDeleteRenderbuffers
#define glDeleteShader nxglDeleteShader
#define glDeleteTextures nxglDeleteTextures
#define glDepthFunc nxglDepthFunc
#define glDepthMask nxglDepthMask
#define glDepthRangef nxglDepthRangef
#define glDisable nxglDisable
#define glDisableVertexAttribArray nxglDisableVertexAttribArray
#define glDrawArrays nxglDrawArrays
#define glDrawElements nxglDrawElements
#define glEnable nxglEnable
#define glEnableVertexAttribArray nxglEnableVertexAttribArray
#define glFinish nxglFinish
#define glFramebufferRenderbuffer nxglFramebufferRenderbuffer
#define glFramebufferTexture2D nxglFramebufferTexture2D
#define glFrontFace nxglFrontFace
#define glGenBuffers nxglGenBuffers
#define glGenerateMipmap nxglGenerateMipmap
#define glGenFramebuffers nxglGenFramebuffers
#define glGenRenderbuffers nxglGenRenderbuffers
#define glGenTextures nxglGenTextures
#define glGetActiveUniform nxglGetActiveUniform
#define glGetError nxglGetError
#define glGetIntegerv nxglGetIntegerv
#define glGetProgramInfoLog nxglGetProgramInfoLog
#define glGetProgramiv nxglGetProgramiv
#define glGetShaderInfoLog nxglGetShaderInfoLog
#define glGetShaderiv nxglGetShaderiv
#define glGetString nxglGetString
#define glGetUniformLocation nxglGetUniformLocation
#define glLinkProgram nxglLinkProgram
#define glPixelStorei nxglPixelStorei
#define glReadPixels nxglReadPixels
#define glRenderbufferStorage nxglRenderbufferStorage
#define glScissor nxglScissor
#define glShaderSource nxglShaderSource
#define glTexImage2D nxglTexImage2D
#define glTexParameteri nxglTexParameteri
#define glTexSubImage2D nxglTexSubImage2D
#define glUniform1f nxglUniform1f
#define glUniform1i nxglUniform1i
#define glUniform2f nxglUniform2f
#define glUniform4f nxglUniform4f
#define glUniform4fv nxglUniform4fv
#define glUseProgram nxglUseProgram
#define glVertexAttribPointer nxglVertexAttribPointer
#define glViewport nxglViewport
#define eglGetDisplay nxeglGetDisplay
#define eglInitialize nxeglInitialize
#define eglBindAPI nxeglBindAPI
#define eglChooseConfig nxeglChooseConfig
#define eglCreatePbufferSurface nxeglCreatePbufferSurface
#define eglCreateContext nxeglCreateContext
#define eglMakeCurrent nxeglMakeCurrent
#define eglSwapBuffers nxeglSwapBuffers
#define eglGetError nxeglGetError
#define eglGetProcAddress nxeglGetProcAddress
