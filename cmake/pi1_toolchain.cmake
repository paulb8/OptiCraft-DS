# Raspberry Pi 1 (ARM1176JZF-S / ARMv6) Linux cross-compilation toolchain.
#
# IMPORTANT: Ubuntu's arm-linux-gnueabihf compiler targets ARMv7 by default.
# Passing -march=armv6 changes application code generation but does not change
# the compiler's prebuilt startup objects (crt1.o/crti.o/crtbegin.o). Those
# ARMv7 objects were the source of the v7 ELF attribute in the previous build.
#
# CI installs the ARMv6-configured crosstool-NG toolchain:
#   https://github.com/tttapa/docker-arm-cross-toolchain
# Prefix: armv6-rpi-linux-gnueabihf-
#
# PI_SYSROOT may override the compiler's Raspberry Pi OS sysroot when a
# matching target root filesystem is supplied by the build environment.

set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR armv6l)
set(PI_PLATFORM ON CACHE BOOL "Build Raspberry Pi platform" FORCE)

if(DEFINED ENV{PI1_TOOLCHAIN_ROOT} AND NOT "$ENV{PI1_TOOLCHAIN_ROOT}" STREQUAL "")
    set(_PI1_TOOLCHAIN_ROOT "$ENV{PI1_TOOLCHAIN_ROOT}")
else()
    get_filename_component(_PI1_TOOLCHAIN_ROOT
        "${CMAKE_CURRENT_LIST_DIR}/../opt/x-tools/armv6-rpi-linux-gnueabihf" ABSOLUTE)
endif()

set(_PI1_TRIPLE_ROOT "${_PI1_TOOLCHAIN_ROOT}/armv6-rpi-linux-gnueabihf")
set(CMAKE_C_COMPILER "${_PI1_TOOLCHAIN_ROOT}/bin/armv6-rpi-linux-gnueabihf-gcc")
set(CMAKE_CXX_COMPILER "${_PI1_TOOLCHAIN_ROOT}/bin/armv6-rpi-linux-gnueabihf-g++")
set(CMAKE_ASM_COMPILER "${_PI1_TOOLCHAIN_ROOT}/bin/armv6-rpi-linux-gnueabihf-gcc")

if(DEFINED PI_SYSROOT AND NOT PI_SYSROOT STREQUAL "")
    set(CMAKE_SYSROOT "${PI_SYSROOT}")
else()
    set(CMAKE_SYSROOT "${_PI1_TRIPLE_ROOT}/sysroot")
endif()
if(NOT EXISTS "${CMAKE_SYSROOT}/usr/include")
    message(FATAL_ERROR "ARMv6 Raspberry Pi sysroot is missing: ${CMAKE_SYSROOT}")
endif()

set(_PI1_CPU_FLAGS "-marm -march=armv6 -mtune=arm1176jzf-s -mfpu=vfp -mfloat-abi=hard")
set(CMAKE_C_FLAGS_INIT "${_PI1_CPU_FLAGS}")
set(CMAKE_CXX_FLAGS_INIT "${_PI1_CPU_FLAGS}")
set(CMAKE_ASM_FLAGS_INIT "${_PI1_CPU_FLAGS}")
set(CMAKE_EXE_LINKER_FLAGS_INIT "${_PI1_CPU_FLAGS}")

set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
set(CMAKE_FIND_ROOT_PATH "${CMAKE_SYSROOT}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
# Search the ARMv6 sysroot first, but permit explicit CI-provided target
# development headers/linker stubs under /usr for EGL/GLES/DRM discovery.
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY BOTH)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE BOTH)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE BOTH)

# SDL's KMS/DRM checks need the ARMHF development .pc files installed
# by CI. Keep pkg-config rooted at the target multiarch metadata rather than
# replacing it with the toolchain sysroot, which does not contain these CI
# development packages. The compiler and CMake library discovery remain
# governed by CMAKE_SYSROOT above.
set(ENV{PKG_CONFIG_SYSROOT_DIR} "/")
set(ENV{PKG_CONFIG_LIBDIR}
    "/usr/lib/arm-linux-gnueabihf/pkgconfig:/usr/share/pkgconfig")
set(ENV{PKG_CONFIG_PATH} "")
