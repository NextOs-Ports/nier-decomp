# nier - ReXGlue Recompiled Project
#
# SDK boilerplate lives in cmake/rexglue.cmake.

cmake_minimum_required(VERSION 3.25)
project(nier LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(cmake/rexglue.cmake)

# Sources
set(NIER_SOURCES
    src/main.cpp
    src/cpu_profile.cpp
    src/timing_probe.cpp
    src/thread_policy.cpp
    src/audio_reverb.cpp
    src/spatial_hooks.cpp
    src/virtual_pad_probe.cpp
)

if(WIN32)
    add_executable(nier WIN32 ${NIER_SOURCES})
else()
    add_executable(nier ${NIER_SOURCES})
endif()

rexglue_setup_target(nier)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(NIER_AUDIO_HOOK_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/audio_clock.cpp")
    target_sources(nier PRIVATE "${NIER_AUDIO_HOOK_SOURCE}")
    target_link_libraries(nier PRIVATE rt)
endif()

# Renderizador GLES2 próprio (port/render, C1). Ver docs/RENDER.md.
option(NIER_THINLTO "ThinLTO with the approved four-job link limit" OFF)
option(NIER_RENDER_GLES2 "Renderizador GLES2 nativo (ganchos do D3D 9328)" OFF)
if(NIER_RENDER_GLES2)
    add_subdirectory(render)
    target_sources(nier PRIVATE $<TARGET_OBJECTS:nier_render>)
    target_link_libraries(nier PRIVATE nier_render_deps)
    rexglue_apply_target_settings(nier_render)
endif()

# Reconstruções verificadas (src/decomp, D1) como definição forte de sub_XXXXXXXX: o
# recompilado é alias fraco de __imp__sub_X, então o símbolo nativo vence no link e na
# tabela de funções (PPCFuncMappings usa sub_X). Lista = `verified` em progress/functions.json
# (+ rodadas do nierverify em NIER_DECOMP_RUNS, subconjunto em NIER_DECOMP_OVERRIDES_LIST (bisseção)). Ver
# tools/decomp/gen_overrides_header.py; o pós-build prova com check_overrides.py quem venceu.
option(NIER_DECOMP_OVERRIDES "Reconstruções verificadas de src/decomp substituem o código recompilado" ON)
set(NIER_DECOMP_RUNS "" CACHE STRING "Rodadas do nierverify (JSON; separar com ;) que somam às verificadas")
set(NIER_DECOMP_OVERRIDES_LIST "" CACHE FILEPATH "Arquivo com um sub_X por linha: só esses substituem (A/B)")
set(NIER_DECOMP_EXCLUDE "" CACHE FILEPATH "Arquivo com um sub_X por linha a NÃO substituir")
if(NIER_DECOMP_OVERRIDES)
    set(NIER_DECOMP_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/..")
    set(NIER_DECOMP_HEADER "${CMAKE_CURRENT_BINARY_DIR}/nier_decomp_overrides.h")
    set(NIER_DECOMP_GEN_ARGS "${NIER_DECOMP_ROOT}/progress/functions.json" "${NIER_DECOMP_HEADER}")
    if(NIER_AUDIO_HOOK_SOURCE)
        list(APPEND NIER_DECOMP_GEN_ARGS --hook-source "${NIER_AUDIO_HOOK_SOURCE}")
    endif()
    foreach(run IN LISTS NIER_DECOMP_RUNS)
        list(APPEND NIER_DECOMP_GEN_ARGS --run "${run}")
    endforeach()
    if(NIER_DECOMP_OVERRIDES_LIST)
        list(APPEND NIER_DECOMP_GEN_ARGS --only "${NIER_DECOMP_OVERRIDES_LIST}")
    endif()
    if(NIER_DECOMP_EXCLUDE)
        list(APPEND NIER_DECOMP_GEN_ARGS --exclude "${NIER_DECOMP_EXCLUDE}")
    endif()
    execute_process(COMMAND python3 "${NIER_DECOMP_ROOT}/tools/decomp/gen_overrides_header.py" ${NIER_DECOMP_GEN_ARGS}
        RESULT_VARIABLE NIER_DECOMP_GEN_RESULT)
    if(NOT NIER_DECOMP_GEN_RESULT EQUAL 0)
        message(FATAL_ERROR "gen_overrides_header.py falhou")
    endif()
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${NIER_DECOMP_ROOT}/progress/functions.json" "${CMAKE_CURRENT_SOURCE_DIR}/render/d3d_hooks.cpp"
        ${NIER_AUDIO_HOOK_SOURCE} ${NIER_DECOMP_RUNS} ${NIER_DECOMP_OVERRIDES_LIST} ${NIER_DECOMP_EXCLUDE})
    file(GLOB_RECURSE NIER_DECOMP_SOURCES CONFIGURE_DEPENDS "${NIER_DECOMP_ROOT}/src/decomp/*.cpp")
    add_library(nier_decomp OBJECT ${NIER_DECOMP_SOURCES})
    target_include_directories(nier_decomp PRIVATE
        "${NIER_DECOMP_ROOT}/include" "${REXGLUE_ENTRYPOINT_INCLUDE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}")
    target_link_libraries(nier_decomp PRIVATE rex::runtime)
    rexglue_apply_target_settings(nier_decomp)
    add_dependencies(nier_decomp nier_codegen)
    target_sources(nier PRIVATE $<TARGET_OBJECTS:nier_decomp>)
    find_program(NIER_LLVM_NM NAMES llvm-nm nm)
    add_custom_command(TARGET nier POST_BUILD
        COMMAND python3 "${NIER_DECOMP_ROOT}/tools/decomp/check_overrides.py" $<TARGET_FILE:nier>
            "${CMAKE_CURRENT_BINARY_DIR}/nier_decomp_overrides.txt" --nm "${NIER_LLVM_NM}"
            --json "${CMAKE_CURRENT_BINARY_DIR}/nier_decomp_overrides.json"
        COMMENT "Prova de link: reconstruções que venceram o recompilado")
endif()

# Optional protocol-only backend for CPU boot diagnostics. It produces no image.
set(REXGLUE_PLUGIN_SOURCE "" CACHE PATH "Private ReXGlue source matching the SDK")
if(REXGLUE_PLUGIN_SOURCE)
    set(_gpu_processor "${REXGLUE_PLUGIN_SOURCE}/src/graphics/command_processor.cpp")
    set(_gpu_wait_patch "${CMAKE_CURRENT_SOURCE_DIR}/../tools/recomp/sdk/null-gpu-event.patch")
    set(_gpu_worker "${CMAKE_CURRENT_BINARY_DIR}/private-gpu/command_processor.cpp")
    add_custom_command(OUTPUT "${_gpu_worker}"
        COMMAND ${CMAKE_COMMAND} "-DINPUT=${_gpu_processor}" "-DOUTPUT=${_gpu_worker}"
            "-DPATCH=${_gpu_wait_patch}" -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/prepare_gpu_wait.cmake"
        DEPENDS "${_gpu_processor}" "${_gpu_wait_patch}" "${CMAKE_CURRENT_SOURCE_DIR}/cmake/prepare_gpu_wait.cmake"
        VERBATIM)
    add_library(rexgpu-null SHARED
        src/diagnostic_null_gpu.cpp
        ${REXGLUE_PLUGIN_SOURCE}/src/graphics/graphics_system.cpp
        "${_gpu_worker}"
        ${REXGLUE_PLUGIN_SOURCE}/src/graphics/register_file.cpp
        ${REXGLUE_PLUGIN_SOURCE}/src/graphics/registers.cpp
        ${REXGLUE_PLUGIN_SOURCE}/src/graphics/flags.cpp)
    target_link_libraries(rexgpu-null PRIVATE rex::runtime)
    target_include_directories(rexgpu-null PRIVATE ${REXGLUE_PLUGIN_SOURCE}/thirdparty/renderdoc
        ${REXGLUE_PLUGIN_SOURCE}/src/graphics)
    target_link_options(rexgpu-null PRIVATE -Wl,--no-undefined)
    rexglue_apply_target_settings(rexgpu-null)
endif()

if(NIER_THINLTO)
    target_compile_options(nier PRIVATE -flto=thin)
    target_compile_options(nier_recomp PRIVATE -flto=thin)
    foreach(component nier_decomp nier_render)
        if(TARGET ${component})
            target_compile_options(${component} PRIVATE -flto=thin)
        endif()
    endforeach()
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        target_link_options(nier PRIVATE "-Wl,--build-id=sha1")
    endif()
    target_link_options(nier PRIVATE -fuse-ld=lld -flto=thin
        "-Wl,--thinlto-jobs=4"
        "-Wl,--thinlto-cache-dir=${CMAKE_CURRENT_BINARY_DIR}/thinlto-cache")
endif()
option(NIER_VMX_SWAP "Inversão de bytes do VMX com máscara constante (REV64+EXT)" ON)
if(NIER_VMX_SWAP AND CMAKE_SYSTEM_PROCESSOR STREQUAL "aarch64")
    foreach(component nier_recomp nier_decomp)
        if(TARGET ${component})
            target_compile_options(${component} PRIVATE "SHELL:-include \"${CMAKE_CURRENT_SOURCE_DIR}/src/vmx_swap.h\"")
        endif()
    endforeach()
endif()
# Ordem das funções quentes na ligação (menos páginas e linhas de L1I tocadas por quadro); tools/prof/ordem.py gera a lista.
set(NIER_ORDER_FILE "" CACHE FILEPATH "Lista para --symbol-ordering-file")
if(NIER_ORDER_FILE)
    target_link_options(nier PRIVATE "-Wl,--symbol-ordering-file=${NIER_ORDER_FILE}" -Wl,--no-warn-symbol-ordering)
    set_property(TARGET nier APPEND PROPERTY LINK_DEPENDS "${NIER_ORDER_FILE}")
endif()
# PGO: NIER_PGO=generate instrumenta (NIER_PGO_RUNTIME = libclang_rt.profile do alvo); NIER_PGO=use aplica NIER_PGO_PROFILE.
set(NIER_PGO "" CACHE STRING "generate ou use")
set(NIER_PGO_RUNTIME "" CACHE FILEPATH "Runtime de perfil do alvo")
set(NIER_PGO_PROFILE "" CACHE FILEPATH "Perfil .profdata da gameplay")
if(NIER_PGO)
    foreach(component nier nier_recomp nier_decomp nier_render)
        if(TARGET ${component})
            if(NIER_PGO STREQUAL "generate")
                target_compile_options(${component} PRIVATE -fprofile-generate)
            else()
                target_compile_options(${component} PRIVATE "-fprofile-use=${NIER_PGO_PROFILE}"
                    -Wno-profile-instr-out-of-date -Wno-profile-instr-unprofiled -Wno-backend-plugin)
            endif()
        endif()
    endforeach()
    if(NIER_PGO STREQUAL "generate")
        target_sources(nier PRIVATE src/pgo_dump.cpp)
        target_link_libraries(nier PRIVATE "${NIER_PGO_RUNTIME}")
        target_link_options(nier PRIVATE -Wl,-u,__llvm_profile_runtime)
    endif()
endif()
if(CMAKE_CROSSCOMPILING)
    set(REXGLUE_HOST_TOOL "" CACHE FILEPATH "Host rexglue code generator")
    if(REXGLUE_HOST_TOOL)
        set_target_properties(rex::rexglue PROPERTIES IMPORTED_LOCATION_RELEASE "${REXGLUE_HOST_TOOL}"
            IMPORTED_LOCATION "${REXGLUE_HOST_TOOL}")
    endif()
endif()

# The SDK helper provides $ORIGIN but only stages the shared runtime on macOS.
set(NIER_RUNTIME_LIBRARY "" CACHE FILEPATH "Private rebuilt runtime to stage after linking")
if(UNIX AND NOT APPLE)
    set(NIER_STAGE_RUNTIME "$<TARGET_FILE:rex::runtime>")
    if(NIER_RUNTIME_LIBRARY)
        set(NIER_STAGE_RUNTIME "${NIER_RUNTIME_LIBRARY}")
    endif()
    add_custom_command(TARGET nier POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${NIER_STAGE_RUNTIME}" $<TARGET_FILE_DIR:nier>)
endif()

option(NIER_BUILD_LIFECYCLE_PROBE "Build synthetic SDL event integration check" OFF)
if(NIER_BUILD_LIFECYCLE_PROBE)
    add_executable(nier_lifecycle_probe tests/lifecycle_probe.cpp)
    target_include_directories(nier_lifecycle_probe PRIVATE src)
    target_link_libraries(nier_lifecycle_probe PRIVATE rex::runtime)
endif()

option(NIER_BUILD_SERVICE_PROBE "Build synthetic audio conversion/XContent persistence check" OFF)
if(NIER_BUILD_SERVICE_PROBE)
    add_executable(nier_services_probe tests/runtime_services_probe.cpp)
    target_link_libraries(nier_services_probe PRIVATE rex::runtime)
    rexglue_apply_target_settings(nier_services_probe)
endif()
