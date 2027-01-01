cmake_minimum_required(VERSION 3.22)
project(VoxelCraft LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

set(VC_WARNINGS -Wall -Wextra -Wno-missing-field-initializers)

set(VC_SANITIZE "" CACHE STRING "Sanitizers do GCC/Clang: vazio, address,undefined ou thread")
set_property(CACHE VC_SANITIZE PROPERTY STRINGS "" "address,undefined" "thread")
if(VC_SANITIZE)
  add_compile_options(-fsanitize=${VC_SANITIZE} -fno-sanitize-recover=all -fno-omit-frame-pointer -g)
  add_link_options(-fsanitize=${VC_SANITIZE})
endif()

# ---------------------------------------------------------------- núcleo (sem GPU)
find_package(Threads REQUIRED)
add_library(vc_core STATIC
  src/core/noise.cpp
  src/core/terrain.cpp
  src/core/world.cpp
  src/core/mesher.cpp
  src/core/chunk_streamer.cpp
  src/core/save.cpp
  src/core/player.cpp
  src/core/texture_gen.cpp
  src/core/touch_controls.cpp)
target_include_directories(vc_core PUBLIC src)
target_link_libraries(vc_core PUBLIC Threads::Threads)
# Sem contração em FMA (padrão do clang arm64): a mesma seed gera o mesmo terreno em qualquer CPU.
target_compile_options(vc_core PRIVATE ${VC_WARNINGS} -ffp-contract=off)

# ---------------------------------------------------------------- shaders embutidos
include(cmake/Shaders.cmake)
set(VC_SHADER_DIR "${CMAKE_BINARY_DIR}/generated/shaders")
vc_add_shaders(vc_shaders "${VC_SHADER_DIR}"
  shaders/voxel.vert shaders/voxel.frag shaders/ui.vert shaders/ui.frag)

# ---------------------------------------------------------------- engine (Vulkan)
add_library(vc_engine STATIC
  src/render/gpu.cpp
  src/render/swapchain.cpp
  src/render/pipelines.cpp
  src/render/block_textures.cpp
  src/render/chunk_meshes.cpp
  src/render/renderer.cpp
  src/game/game.cpp)
add_dependencies(vc_engine vc_shaders)
target_include_directories(vc_engine PRIVATE "${VC_SHADER_DIR}")
target_compile_options(vc_engine PRIVATE ${VC_WARNINGS})

if(ANDROID)
  # Vulkan vem do NDK (headers + libvulkan.so do sistema).
  target_link_libraries(vc_engine PUBLIC vc_core vulkan)

  set(GLUE_DIR "${ANDROID_NDK}/sources/android/native_app_glue")
  add_library(native_app_glue STATIC "${GLUE_DIR}/android_native_app_glue.c")
  target_include_directories(native_app_glue PUBLIC "${GLUE_DIR}")

  add_library(voxelcraft SHARED src/platform/android/android_main.cpp)
  target_compile_options(voxelcraft PRIVATE ${VC_WARNINGS})
  target_link_libraries(voxelcraft PRIVATE vc_engine native_app_glue android log)
  # ANativeActivity_onCreate é chamado pelo sistema, não pelo nosso código: força o linker a mantê-lo.
  target_link_options(voxelcraft PRIVATE "-u" "ANativeActivity_onCreate")
else()
  find_package(Vulkan REQUIRED)
  # Só a libxcb é usada (find_package(X11) exigiria também a libX11 sem necessidade).
  find_path(VC_XCB_INCLUDE xcb/xcb.h)
  find_library(VC_XCB_LIB xcb)
  if(NOT VC_XCB_INCLUDE OR NOT VC_XCB_LIB)
    message(FATAL_ERROR "libxcb (headers) não encontrada")
  endif()
  target_link_libraries(vc_engine PUBLIC vc_core Vulkan::Vulkan)

  add_executable(voxelcraft src/platform/desktop/desktop_main.cpp)
  target_compile_options(voxelcraft PRIVATE ${VC_WARNINGS})
  target_include_directories(voxelcraft PRIVATE "${VC_XCB_INCLUDE}")
  target_link_libraries(voxelcraft PRIVATE vc_engine "${VC_XCB_LIB}")

  option(VC_BUILD_TESTS "Compilar testes do núcleo" ON)
  if(VC_BUILD_TESTS)
    enable_testing()
    add_executable(core_tests tests/main.cpp)
    target_compile_options(core_tests PRIVATE ${VC_WARNINGS})
    target_link_libraries(core_tests PRIVATE vc_core)
    foreach(area terrain world mesher streamer save player touch render_math)
      target_sources(core_tests PRIVATE tests/test_${area}.cpp)
      add_test(NAME ${area} COMMAND core_tests ${area})
    endforeach()
  endif()
endif()
