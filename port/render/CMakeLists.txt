# Renderizador GLES2 do NieR (Mali-450). OBJECT de propósito: os ganchos REX_HOOK_RAW substituem os
# símbolos fracos sub_XXXXXXXX do código gerado, e uma biblioteca estática não seria puxada pelo linker.
#
# Tradutor Xenos -> ESSL: dependência PRIVADA fixada (nunca neste repositório público).
#   NIER_XENOS_TRANSLATOR_DIR = diretório com xenos_shader.{h,cpp} e depth_codec.h de
#   NextOs-Ports/dmc3-hd-nextos commit c76b074fc36fa4639ce9f167d5dcfbf9a7ba565e (runtime/).
#   O build confere o SHA-256 de cada arquivo; patches privados ficam em NIER_XENOS_TRANSLATOR_PATCHED.
cmake_minimum_required(VERSION 3.25)
if(NOT PROJECT_NAME)
  project(nier_render LANGUAGES CXX)
  set(CMAKE_CXX_STANDARD 23)
endif()

find_package(SDL3 REQUIRED CONFIG)
# NIER_RENDER_VULKAN: o mesmo renderizador sobre o nxgl (subconjunto GLES2 implementado em Vulkan, vk/nxgl_vk.*).
option(NIER_RENDER_VULKAN "Renderizador sobre Vulkan (nxgl) em vez do driver GLES2" OFF)
if(NOT NIER_RENDER_VULKAN)
  find_library(NIER_GLESV2 GLESv2 REQUIRED)
  find_library(NIER_EGL EGL REQUIRED)
endif()

set(NIER_XENOS_TRANSLATOR_DIR "" CACHE PATH "Tradutor Xenos->ESSL privado (dmc3-hd-nextos c76b074 runtime/)")
set(NIER_XENOS_TRANSLATOR_PATCHED OFF CACHE BOOL "Aceitar xenos_shader.cpp com patch privado (hash registrado no diário)")

add_library(nier_render_deps INTERFACE)
if(NIER_RENDER_VULKAN)
  find_library(NIER_VULKAN vulkan REQUIRED)
  # VMA e glslang vêm do SDK (prefixo), fora do sysroot no build cruzado
  find_path(NIER_VMA_INCLUDE vk_mem_alloc.h HINTS ${CMAKE_PREFIX_PATH} PATH_SUFFIXES include NO_CMAKE_FIND_ROOT_PATH REQUIRED)
  # glslang 11 estático do SDK ReXGlue (o mesmo no PC e no ARM64: SPIR-V idêntico); cabeçalhos C em vk/third_party.
  set(_glslang_libs)
  foreach(_l glslang MachineIndependent GenericCodeGen OGLCompiler OSDependent SPIRV)
    find_library(NIER_GLSLANG_${_l} NAMES lib${_l}.a HINTS ${CMAKE_PREFIX_PATH} PATH_SUFFIXES lib NO_CMAKE_FIND_ROOT_PATH REQUIRED)
    list(APPEND _glslang_libs ${NIER_GLSLANG_${_l}})
  endforeach()
  add_library(nier_nxgl STATIC ${CMAKE_CURRENT_SOURCE_DIR}/vk/nxgl_vk.cpp ${CMAKE_CURRENT_SOURCE_DIR}/vk/essl_vk.cpp)
  # Aquário (aarch64): ponte de tela DRM/dma-heap; PC: sem tela (prova por captura)
  if(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
    find_path(NIER_DRM_INCLUDE xf86drm.h PATH_SUFFIXES libdrm REQUIRED)  # libdrm carregada por dlopen
    target_sources(nier_nxgl PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/vk/nxgl_display_drm.cpp)
    target_compile_definitions(nier_nxgl PRIVATE NXGL_DISPLAY_DRM)
    target_include_directories(nier_nxgl PRIVATE ${NIER_DRM_INCLUDE} ${NIER_DRM_INCLUDE}/libdrm)
    target_link_libraries(nier_nxgl PUBLIC ${CMAKE_DL_LIBS})
  endif()
  target_include_directories(nier_nxgl PRIVATE ${NIER_VMA_INCLUDE} ${CMAKE_CURRENT_SOURCE_DIR}/vk/third_party/glslang)
  set_target_properties(nier_nxgl PROPERTIES POSITION_INDEPENDENT_CODE ON)
  find_package(Threads REQUIRED)
  set(_vulkan_link "${NIER_VULKAN}")
  if(NIER_THINLTO AND CMAKE_CROSSCOMPILING AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    # Some firmware loaders expose unversioned Vulkan entry points under ELF
    # version index zero. lld can use LLVM's link-only interface for that same
    # loader. The executable still loads its firmware SONAME at runtime.
    get_filename_component(_compiler_bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
    find_program(NIER_LLVM_IFS llvm-ifs HINTS "${_compiler_bin}" NO_CMAKE_FIND_ROOT_PATH)
    if(NIER_LLVM_IFS)
      set(_interface_dir "${CMAKE_CURRENT_BINARY_DIR}/link-interfaces")
      set(_vulkan_link "${_interface_dir}/libvulkan.so")
      add_custom_command(OUTPUT "${_vulkan_link}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${_interface_dir}"
        COMMAND "${NIER_LLVM_IFS}" --input-format=ELF "--output-elf=${_vulkan_link}" "${NIER_VULKAN}"
        DEPENDS "${NIER_VULKAN}" VERBATIM)
      add_custom_target(nier_vulkan_interface DEPENDS "${_vulkan_link}")
      add_dependencies(nier_nxgl nier_vulkan_interface)
    endif()
  endif()
  target_link_libraries(nier_nxgl PUBLIC ${_vulkan_link} "-Wl,--start-group" ${_glslang_libs} "-Wl,--end-group" Threads::Threads)
  target_compile_definitions(nier_render_deps INTERFACE NIER_RENDER_VULKAN)
  target_link_libraries(nier_render_deps INTERFACE SDL3::SDL3 nier_nxgl)
else()
  target_link_libraries(nier_render_deps INTERFACE SDL3::SDL3 ${NIER_GLESV2} ${NIER_EGL})
endif()

# meshoptimizer (MIT): LOD dos grupos do cenário
file(GLOB NIER_MESHOPT_SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/third_party/meshoptimizer/*.cpp)
add_library(nier_meshopt STATIC ${NIER_MESHOPT_SOURCES})
target_link_libraries(nier_render_deps INTERFACE nier_meshopt)
set(NIER_RENDER_CORE ${CMAKE_CURRENT_SOURCE_DIR}/renderer.cpp ${CMAKE_CURRENT_SOURCE_DIR}/shader_runtime.cpp ${CMAKE_CURRENT_SOURCE_DIR}/test_input.cpp)
if(NIER_XENOS_TRANSLATOR_DIR)
  set(_pins
    "xenos_shader.h=d822eb324c1b69ceaf047a47e6ff3b773d541d19df9da2848eb70e468f82ba4d"
    "depth_codec.h=8412c715a1e75f9e0f92bda523f53137c3eb6611edd9e44c06816d338f072571"
    "xenos_shader.cpp=d46a61fe7e5a062e5f069dccfcb8b6d9937a10d0ed71919aeff13884b7bdab7a")
  foreach(_pin ${_pins})
    string(REPLACE "=" ";" _kv ${_pin})
    list(GET _kv 0 _file)
    list(GET _kv 1 _want)
    file(SHA256 "${NIER_XENOS_TRANSLATOR_DIR}/${_file}" _got)
    if(NOT _got STREQUAL _want)
      if(_file STREQUAL "xenos_shader.cpp" AND NIER_XENOS_TRANSLATOR_PATCHED)
        message(STATUS "nier_render: xenos_shader.cpp com patch privado, sha256 ${_got}")
      else()
        message(FATAL_ERROR "nier_render: ${_file} sha256 ${_got} difere do pino c76b074 (${_want})")
      endif()
    endif()
  endforeach()
  # Annotate a private build copy, preserving shared translator fixes and pins.
  set(_lod_translator "${CMAKE_CURRENT_BINARY_DIR}/lod-translator")
  set(_lod_script "${CMAKE_CURRENT_SOURCE_DIR}/../../tools/shaders/prepare_lod_translator.py")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_lod_script}" "${NIER_XENOS_TRANSLATOR_DIR}/xenos_shader.cpp")
  execute_process(COMMAND python3 "${_lod_script}" "${NIER_XENOS_TRANSLATOR_DIR}" "${_lod_translator}"
    RESULT_VARIABLE _lod_status OUTPUT_VARIABLE _lod_sha OUTPUT_STRIP_TRAILING_WHITESPACE)
  if(NOT _lod_status EQUAL 0)
    message(FATAL_ERROR "Could not annotate the private translator for constant register LOD")
  endif()
  message(STATUS "nier_render: annotated LOD translator sha256 ${_lod_sha}")
  set(NIER_XENOS_TRANSLATOR_DIR "${_lod_translator}")
  list(APPEND NIER_RENDER_CORE ${NIER_XENOS_TRANSLATOR_DIR}/xenos_shader.cpp)
endif()

if(TARGET rex::runtime)
  add_library(nier_render OBJECT ${NIER_RENDER_CORE} ${CMAKE_CURRENT_SOURCE_DIR}/d3d_hooks.cpp)
  target_link_libraries(nier_render PRIVATE rex::runtime nier_render_deps)
else()
  add_library(nier_render OBJECT ${NIER_RENDER_CORE})
  target_link_libraries(nier_render PRIVATE nier_render_deps)
endif()
target_include_directories(nier_render PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
if(NIER_XENOS_TRANSLATOR_DIR)
  target_include_directories(nier_render PRIVATE ${NIER_XENOS_TRANSLATOR_DIR})
  target_compile_definitions(nier_render PRIVATE NIER_HAVE_XENOS_TRANSLATOR NEXTOS_GLES2)
endif()

if(NOT TARGET rex::runtime)
  add_executable(nier_render_selftest ${CMAKE_CURRENT_SOURCE_DIR}/selftest.cpp $<TARGET_OBJECTS:nier_render>)
  target_link_libraries(nier_render_selftest PRIVATE nier_render_deps)
  target_include_directories(nier_render_selftest PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
endif()

# Production Resolve paths with synthetic RGBA data; no game or translator needed.
add_executable(nier_resolve_alpha_test EXCLUDE_FROM_ALL
  ${CMAKE_CURRENT_SOURCE_DIR}/../tests/resolve_alpha_test.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/shader_runtime.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/test_input.cpp)
target_link_libraries(nier_resolve_alpha_test PRIVATE nier_render_deps)

add_executable(nier_texture_gamma_test EXCLUDE_FROM_ALL ${CMAKE_CURRENT_SOURCE_DIR}/../tests/texture_gamma_test.cpp)
target_link_libraries(nier_texture_gamma_test PRIVATE nier_render_deps)

if(NIER_RENDER_VULKAN AND UNIX)
  add_executable(nier_pipeline_cache_file_test EXCLUDE_FROM_ALL ${CMAKE_CURRENT_SOURCE_DIR}/../tests/pipeline_cache_file_test.cpp)
  target_link_libraries(nier_pipeline_cache_file_test PRIVATE Threads::Threads)
endif()
add_executable(nier_mesh_cache_lifetime_test EXCLUDE_FROM_ALL
  ${CMAKE_CURRENT_SOURCE_DIR}/../tests/mesh_cache_lifetime_test.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/shader_runtime.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/test_input.cpp)
target_link_libraries(nier_mesh_cache_lifetime_test PRIVATE nier_render_deps)
add_executable(nier_cluster_visibility_test EXCLUDE_FROM_ALL ${CMAKE_CURRENT_SOURCE_DIR}/../tests/cluster_visibility_test.cpp)

add_executable(nier_constant_lod_test EXCLUDE_FROM_ALL ${CMAKE_CURRENT_SOURCE_DIR}/../tests/constant_lod_test.cpp)
add_executable(nier_fog_filter_test EXCLUDE_FROM_ALL ${CMAKE_CURRENT_SOURCE_DIR}/../tests/fog_filter_test.cpp)
add_executable(nier_cube_radiance_test EXCLUDE_FROM_ALL ${CMAKE_CURRENT_SOURCE_DIR}/../tests/cube_radiance_test.cpp)
add_executable(nier_constant_lod_gpu_test EXCLUDE_FROM_ALL
  ${CMAKE_CURRENT_SOURCE_DIR}/../tests/constant_lod_gpu_test.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/shader_runtime.cpp ${CMAKE_CURRENT_SOURCE_DIR}/test_input.cpp)
target_link_libraries(nier_constant_lod_gpu_test PRIVATE nier_render_deps)

add_executable(nier_tarjas_driver_probe EXCLUDE_FROM_ALL
  ${CMAKE_CURRENT_SOURCE_DIR}/../tests/tarjas_driver_probe.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/shader_runtime.cpp ${CMAKE_CURRENT_SOURCE_DIR}/test_input.cpp)
target_link_libraries(nier_tarjas_driver_probe PRIVATE nier_render_deps)

# C1-K1 banco de replay: reproduz um quadro gravado (NIER_FRAME_DUMP) sem o jogo; mede por modo do A/B.
add_executable(nier_replay_bench EXCLUDE_FROM_ALL
  ${CMAKE_CURRENT_SOURCE_DIR}/../tests/replay_bench.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/shader_runtime.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/test_input.cpp)
target_link_libraries(nier_replay_bench PRIVATE nier_render_deps)
# Gera no PC os .spv dos programas de quadros gravados (mesma chave do jogo). tools/nextos/gerar-spv.sh
add_executable(nier_spv_corpus EXCLUDE_FROM_ALL
  ${CMAKE_CURRENT_SOURCE_DIR}/../tests/spv_corpus.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/shader_runtime.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/test_input.cpp)
target_link_libraries(nier_spv_corpus PRIVATE nier_render_deps)
add_executable(nier_texture_hdr8_test EXCLUDE_FROM_ALL ${CMAKE_CURRENT_SOURCE_DIR}/../tests/texture_hdr8_test.cpp)
add_executable(nier_texture_hdr8_gpu_test EXCLUDE_FROM_ALL
  ${CMAKE_CURRENT_SOURCE_DIR}/../tests/texture_hdr8_gpu_test.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/shader_runtime.cpp ${CMAKE_CURRENT_SOURCE_DIR}/test_input.cpp)
target_link_libraries(nier_texture_hdr8_gpu_test PRIVATE nier_render_deps)

add_executable(nier_village_texture_test EXCLUDE_FROM_ALL ${CMAKE_CURRENT_SOURCE_DIR}/../tests/village_texture_test.cpp)
add_executable(nier_vertex_binding_test EXCLUDE_FROM_ALL ${CMAKE_CURRENT_SOURCE_DIR}/../tests/vertex_binding_test.cpp)
