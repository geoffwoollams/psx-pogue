# psx-pogue: the program in this folder around SwanStation's core (SWANSTATION) and pogue-overlay (POGUE_OVERLAY).
# scripts/build.sh gives the folders. SwanStation's own top CMakeLists.txt only knows how to make a libretro plugin, so its
# parts are added here; what that file sets for them is set here too.
cmake_minimum_required(VERSION 3.22)
project(psx-pogue C CXX ASM)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ${LTO})
set(CMAKE_POLICY_DEFAULT_CMP0069 NEW)
set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
set(CPU_ARCH x64 CACHE STRING "x64 or aarch64")
set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)
find_package(SDL3 REQUIRED CONFIG)

# ---- SwanStation
set(CHDR_WANT_SUBCODE ON)
set(MINIZ_DEFLATE_APIS ON CACHE BOOL "" FORCE) # for states.cpp
file(WRITE ${CMAKE_BINARY_DIR}/swan/version.h "#define GIT_VERSION \"${SWANSTATION_VERSION}\"\n")
add_definitions(-DRETRO_ATOMIC_FORCE_GCC_NEW)
set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -Wno-switch -Wno-class-memaccess -Wno-invalid-offsetof")
add_compile_options(-ffunction-sections -fdata-sections)
add_subdirectory(${SWANSTATION}/dep swan/dep EXCLUDE_FROM_ALL)
include(CheckSymbolExists)
check_symbol_exists(mkstemp "stdlib.h" HAVE_MKSTEMP)
check_symbol_exists(alloca "alloca.h" HAVE_ALLOCA_H)
configure_file(${SWANSTATION}/src/config.h.cmake ${CMAKE_BINARY_DIR}/swan/config.h)
include_directories(${CMAKE_BINARY_DIR}/swan)
add_subdirectory(${SWANSTATION}/src/common swan/common)
add_subdirectory(${SWANSTATION}/src/core swan/core)
set(libretro ${SWANSTATION}/src/libretro)
add_library(swan-libretro STATIC ${libretro}/libretro_audio_stream.cpp ${libretro}/libretro_game_settings.cpp
  ${libretro}/libretro_host_display.cpp ${libretro}/libretro_host_interface.cpp ${libretro}/libretro_settings_interface.cpp)
target_link_libraries(swan-libretro PUBLIC core common glad libretro-common)

# ---- the menu and the title bar
set(POGUE_OVERLAY_DEMO OFF)
add_subdirectory(${POGUE_OVERLAY} pogue-overlay)

# ---- the program
add_executable(psx-pogue main.cpp audio.cpp cable.cpp cards.cpp net.cpp core.cpp crash.cpp discs.cpp game.cpp graphics.cpp input.cpp link.cpp peers.c script.cpp settings.cpp states.cpp
  twin.cpp video.cpp watch.cpp names.S ${POGUE_OVERLAY}/examples/pogue_overlay_gl.c)
set_property(SOURCE peers.c PROPERTY COMPILE_DEFINITIONS _GNU_SOURCE)
set_property(SOURCE names.S APPEND PROPERTY OBJECT_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/names.txt)
set_property(SOURCE names.S APPEND PROPERTY INCLUDE_DIRECTORIES ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(psx-pogue PRIVATE PSX_POGUE_VERSION="${PSX_POGUE_VERSION}" SWANSTATION_VERSION="${SWANSTATION_VERSION}")
target_compile_options(psx-pogue PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -Wno-unused-parameter -Wno-unused-function>)
target_include_directories(psx-pogue PRIVATE ${SWANSTATION}/src ${POGUE_OVERLAY}/examples)
target_link_libraries(psx-pogue PRIVATE swan-libretro chdr-static glad miniz xxhash pogue-overlay-sdl3 pogue-update SDL3::SDL3 Threads::Threads)
target_link_options(psx-pogue PRIVATE -static-libstdc++ -static-libgcc -Wl,--gc-sections -Wl,-z,relro,-z,now)
