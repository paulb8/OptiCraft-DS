# Raspberry Pi 1 Linux / ARMv6 build.
#
# This branch deliberately bypasses the desktop glad/OpenGL stack. SDL creates
# an OpenGL ES 2.0 context and the GLES2 backend supplies the fixed-function
# compatibility surface used by the 1.2.5 game code.

cmake_minimum_required(VERSION 3.21)
include(${CMAKE_SOURCE_DIR}/cmake/SourceSelection.cmake)

set(MC_LOG_LEVEL "1" CACHE STRING "Unified diagnostic verbosity: 0=off, 1=info, 2=debug, 3=trace")
set_property(CACHE MC_LOG_LEVEL PROPERTY STRINGS 0 1 2 3)
option(PI_BOUNDED_WORLD "Bound resident chunks for Raspberry Pi memory limits" ON)
option(PI_NATIVE_BUILD "Build natively on a Raspberry Pi 1 instead of cross-compiling" OFF)

if(PI_NATIVE_BUILD)
    if(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(arm|armv6|armv6l)$")
        message(FATAL_ERROR "PI_NATIVE_BUILD requires a native 32-bit ARM Linux host (Raspberry Pi 1)")
    endif()
    # Apply the ARM1176/VFP flags to SDL2, zlib and the game, not only the
    # final executable.
    add_compile_options(
        -marm
        -march=armv6zk
        -mtune=arm1176jzf-s
        -mfpu=vfp
        -mfloat-abi=hard
    )
    add_link_options(
        -marm
        -march=armv6zk
        -mtune=arm1176jzf-s
        -mfpu=vfp
        -mfloat-abi=hard
    )
endif()

set(SDL_SHARED OFF CACHE BOOL "Build SDL shared library" FORCE)
set(SDL_STATIC ON CACHE BOOL "Build SDL static library" FORCE)
set(SDL_TEST OFF CACHE BOOL "Build SDL tests" FORCE)
set(SDL_OPENGL OFF CACHE BOOL "Do not build desktop OpenGL support" FORCE)
set(SDL_OPENGLES ON CACHE BOOL "Build OpenGL ES support" FORCE)
# This is a console/KMS image: avoid compiling desktop window-system backends.
set(SDL_X11 OFF CACHE BOOL "Disable X11 video driver" FORCE)
set(SDL_WAYLAND OFF CACHE BOOL "Disable Wayland video driver" FORCE)
set(SDL_RPI OFF CACHE BOOL "Disable legacy Raspberry Pi video driver" FORCE)
set(SDL_ALSA ON CACHE BOOL "Enable ALSA audio" FORCE)
set(SDL_PULSEAUDIO OFF CACHE BOOL "Disable PulseAudio backend" FORCE)
set(SDL_JACK OFF CACHE BOOL "Disable JACK backend" FORCE)
# The Pi OS image is intentionally desktop-free. Prefer SDL2 KMS/DRM so the
# game can create its EGL/GLES2 window directly on the HDMI display.
set(SDL_KMSDRM ON CACHE BOOL "Enable the KMS/DRM video driver" FORCE)
set(SDL_KMSDRM_SHARED ON CACHE BOOL "Load KMS/DRM runtime libraries dynamically" FORCE)
set(ZLIB_BUILD_EXAMPLES OFF CACHE BOOL "Build zlib examples" FORCE)

add_subdirectory(${CMAKE_SOURCE_DIR}/external/SDL2 EXCLUDE_FROM_ALL)
add_subdirectory(${CMAKE_SOURCE_DIR}/external/zlib EXCLUDE_FROM_ALL)

# Build SDL_net from pinned source with the same ARMv6 toolchain as the
# game. Ubuntu's prebuilt armhf archive can carry ARMv7 instructions even
# when the final game's own sources are compiled with -march=armv6zk.
include(FetchContent)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "Build Pi dependencies statically" FORCE)
set(SDL2NET_SAMPLES OFF CACHE BOOL "Do not build SDL_net samples" FORCE)
set(SDL2NET_INSTALL OFF CACHE BOOL "Do not install SDL_net during the build" FORCE)
FetchContent_Declare(SDL2_net
    GIT_REPOSITORY https://github.com/libsdl-org/SDL_net.git
    GIT_TAG release-2.2.0
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(SDL2_net)
set(SDL2_NET_INCLUDE_DIR "${sdl2_net_SOURCE_DIR}")

set(_PI_MULTIARCH_LIBRARY_HINTS
    "/usr/lib/arm-linux-gnueabihf"
    "/lib/arm-linux-gnueabihf"
    "/usr/lib/${CMAKE_LIBRARY_ARCHITECTURE}"
    "/lib/${CMAKE_LIBRARY_ARCHITECTURE}"
)

find_package(Threads REQUIRED)
# libzip's configure step uses FindZLIB even though the final target is
# deliberately relinked to our in-tree ARMv6 zlibstatic. In the cross build,
# FindZLIB does not reliably discover the multiarch library on its own.
# Resolve it explicitly so libzip can configure; it is removed from zip's
# final link interface below and is never shipped as a runtime dependency.
find_library(PI_ZLIB_DISCOVERY_LIBRARY NAMES z
    HINTS ${_PI_MULTIARCH_LIBRARY_HINTS} REQUIRED)
set(ZLIB_LIBRARY "${PI_ZLIB_DISCOVERY_LIBRARY}" CACHE FILEPATH
    "Temporary zlib discovery path for libzip configuration" FORCE)
# TexturePackCustom uses libzip. Build it statically with the ARMv6
# toolchain: Ubuntu's libzip SONAME differs from Raspberry Pi OS Trixie's,
# and a host-provided shared library would make the image fail at launch.
set(ENABLE_COMMONCRYPTO OFF CACHE BOOL "Disable unsupported crypto backend" FORCE)
set(ENABLE_GNUTLS OFF CACHE BOOL "Disable optional crypto backend" FORCE)
set(ENABLE_MBEDTLS OFF CACHE BOOL "Disable optional crypto backend" FORCE)
set(ENABLE_OPENSSL OFF CACHE BOOL "Disable optional crypto backend" FORCE)
set(ENABLE_WINDOWS_CRYPTO OFF CACHE BOOL "Disable Windows crypto backend" FORCE)
# libzip probes clonefile() with a link-only check. Cross builds can
# incorrectly enable its macOS-only sys/attr.h path, which is unavailable
# on Linux/ARMv6. Linux uses FICLONERANGE instead when supported.
set(HAVE_CLONEFILE OFF CACHE BOOL "clonefile is unavailable on Linux" FORCE)
# libzip's CMake check can enable its ISO C Annex K memcpy_s path for the
# cross sysroot even though Raspberry Pi OS libcs do not provide it. Fall
# back to libzip's compat.h implementation, which delegates to memcpy().
set(HAVE_MEMCPY_S OFF CACHE BOOL "memcpy_s is unavailable on Raspberry Pi Linux" FORCE)
set(ENABLE_BZIP2 OFF CACHE BOOL "Disable optional zip compression" FORCE)
set(ENABLE_LZMA OFF CACHE BOOL "Disable optional zip compression" FORCE)
set(ENABLE_ZSTD OFF CACHE BOOL "Disable optional zip compression" FORCE)
set(BUILD_TOOLS OFF CACHE BOOL "Do not build libzip tools" FORCE)
set(BUILD_REGRESS OFF CACHE BOOL "Do not build libzip tests" FORCE)
set(BUILD_OSSFUZZ OFF CACHE BOOL "Do not build libzip fuzzers" FORCE)
set(BUILD_EXAMPLES OFF CACHE BOOL "Do not build libzip examples" FORCE)
set(BUILD_DOC OFF CACHE BOOL "Do not build libzip documentation" FORCE)
set(LIBZIP_DO_INSTALL OFF CACHE BOOL "Do not install libzip during the build" FORCE)
FetchContent_Declare(libzip
    GIT_REPOSITORY https://github.com/nih-at/libzip.git
    GIT_TAG v1.11.3
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(libzip)
# libzip's FindZLIB result would otherwise link Ubuntu's prebuilt armhf
# zlib into this ARMv6 executable. Replace that dependency with the same
# in-tree zlibstatic target used by SDL2 and the rest of the game.
get_target_property(_PI_LIBZIP_LINK_LIBRARIES zip LINK_LIBRARIES)
list(REMOVE_ITEM _PI_LIBZIP_LINK_LIBRARIES ZLIB::ZLIB)
list(APPEND _PI_LIBZIP_LINK_LIBRARIES zlibstatic)
set_property(TARGET zip PROPERTY LINK_LIBRARIES "${_PI_LIBZIP_LINK_LIBRARIES}")
target_include_directories(zip PRIVATE "${CMAKE_SOURCE_DIR}/external/zlib")
find_path(PI_GLES2_INCLUDE_DIR GLES2/gl2.h HINTS /opt/vc/include)
find_library(PI_EGL_LIBRARY NAMES brcmEGL EGL
    HINTS /opt/vc/lib ${_PI_MULTIARCH_LIBRARY_HINTS} REQUIRED)
find_library(PI_GLES2_LIBRARY NAMES brcmGLESv2 GLESv2
    HINTS /opt/vc/lib ${_PI_MULTIARCH_LIBRARY_HINTS} REQUIRED)
find_library(PI_BCM_HOST_LIBRARY NAMES bcm_host
    HINTS /opt/vc/lib ${_PI_MULTIARCH_LIBRARY_HINTS})

mcbeta_collect_platform_sources(PI_SOURCES pc)
mcbeta_exclude_sources(PI_SOURCES "[/\\]pc[/\\]win32[/\\]")
mcbeta_exclude_sources(PI_SOURCES "[/\\]pc[/\\]render[/\\]")
mcbeta_exclude_sources(PI_SOURCES "[/\\]pc[/\\]minecraft[/\\]RenderList\\.cpp$")
list(APPEND PI_SOURCES
    "${CMAKE_SOURCE_DIR}/src/pi/minecraft/RenderListPi.cpp"
    "${CMAKE_SOURCE_DIR}/src/pi/minecraft/WorldRendererPi.cpp"
    "${CMAKE_SOURCE_DIR}/src/ps2/audio/Ps2AdpcmStreamDecoder.cpp"
)

file(GLOB_RECURSE PI_HEADERS CONFIGURE_DEPENDS
    "${CMAKE_SOURCE_DIR}/src/*.h"
    "${CMAKE_SOURCE_DIR}/src/*.hpp"
)

# SDL input/audio, Linux storage and settings are reused; only the rendering
# facade is replaced by GLES2. The Pi WorldRenderer/RenderList are selected
# explicitly above because desktop display lists do not exist in GLES2.
mcbeta_select_platform_backends(PI_SOURCES PC GLES2 PC)
# Keep the Pi-specific render-distance and backend settings policy.
mcbeta_exclude_sources(PI_SOURCES "[/\\\\]platform[/\\\\]GameSettingsBackend_PC\\\\.cpp$")
mcbeta_select_backend(PI_SOURCES platform GameSettingsBackend PI
    "[/\\\\]platform[/\\\\]GameSettingsBackend_(PC|WII|PS2|DSI|PI)\\.cpp$")
mcbeta_select_backend(PI_SOURCES platform ClientPlatformPolicy PI
    "[/\\\\]platform[/\\\\]ClientPlatformPolicy_(PC|WII|PS2|DSI|PI)\\.cpp$")

add_executable(OptiCraft ${PI_SOURCES} ${PI_HEADERS})
target_compile_features(OptiCraft PRIVATE cxx_std_17)
set_target_properties(OptiCraft PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED YES
    CXX_EXTENSIONS NO
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/bin/pi1"
)

target_compile_definitions(OptiCraft PRIVATE
    PI_PLATFORM=1
    MC_LINUX
    MC_LOG_LEVEL=${MC_LOG_LEVEL}
    MCBETA_HAVE_LIBZIP=1
    $<$<NOT:$<BOOL:${PI_BOUNDED_WORLD}>>:PLATFORM_BOUNDED_WORLD=0>
)

target_compile_options(OptiCraft PRIVATE
    $<$<CONFIG:Release>:-O2>
    -fno-omit-frame-pointer
    -fno-math-errno
    -fno-trapping-math
)

target_include_directories(OptiCraft PRIVATE
    "${CMAKE_SOURCE_DIR}/src"
    "${CMAKE_SOURCE_DIR}/src/pc"
    "${CMAKE_SOURCE_DIR}/src/pi"
    "${CMAKE_SOURCE_DIR}/external/stb"
    "${CMAKE_SOURCE_DIR}/external/miniaudio"
    "${SDL2_NET_INCLUDE_DIR}"
    "${PI_GLES2_INCLUDE_DIR}"
)

if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 9)
    target_link_libraries(OptiCraft PRIVATE stdc++fs)
endif()

if(PI_GLES2_INCLUDE_DIR)
    target_include_directories(OptiCraft PRIVATE "${PI_GLES2_INCLUDE_DIR}")
endif()

target_link_libraries(OptiCraft PRIVATE
    SDL2_net
    zip
    SDL2::SDL2-static
    zlibstatic
    ${PI_EGL_LIBRARY}
    ${PI_GLES2_LIBRARY}
    Threads::Threads
    m
    dl
)
if(PI_BCM_HOST_LIBRARY)
    target_link_libraries(OptiCraft PRIVATE ${PI_BCM_HOST_LIBRARY})
endif()

# Keep the optional asset staging target usable in a fresh checkout. Users
# place their own game files into these ignored directories before staging.
file(MAKE_DIRECTORY
    "${CMAKE_SOURCE_DIR}/data/assets"
    "${CMAKE_SOURCE_DIR}/data/resources"
)

add_custom_target(pi1-data
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/data/assets" "${CMAKE_SOURCE_DIR}/bin/pi1/assets"
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_SOURCE_DIR}/data/resources" "${CMAKE_SOURCE_DIR}/bin/pi1/resources"
    COMMENT "Staging game assets for Raspberry Pi 1"
    VERBATIM
)

message(STATUS "OptiCraft Raspberry Pi Edition: ARMv6 Linux + SDL2 + OpenGL ES 2")
