# Raspberry Pi 1 (ARM1176JZF-S / ARMv6) Linux cross-compilation toolchain.
#
# Provide PI_SYSROOT when cross-compiling against a Raspberry Pi OS rootfs:
#   cmake -S . -B build/pi1 -DCMAKE_TOOLCHAIN_FILE=cmake/pi1_toolchain.cmake \
#     -DPI_SYSROOT=/path/to/raspberry-pi-sysroot
#
# The compiler must be an ARM hard-float toolchain whose GCC supports ARMv6.
# Debian's generic armhf compiler may default to ARMv7, so explicitly select
# the Pi 1 CPU and its VFP unit.

set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR armv6l)
set(PI_PLATFORM ON CACHE BOOL "Build Raspberry Pi platform" FORCE)

set(CMAKE_C_COMPILER arm-linux-gnueabihf-gcc)
set(CMAKE_CXX_COMPILER arm-linux-gnueabihf-g++)
set(CMAKE_ASM_COMPILER arm-linux-gnueabihf-gcc)

set(_PI1_CPU_FLAGS "-marm -march=armv6zk -mtune=arm1176jzf-s -mfpu=vfp -mfloat-abi=hard")
set(CMAKE_C_FLAGS_INIT "${_PI1_CPU_FLAGS}")
set(CMAKE_CXX_FLAGS_INIT "${_PI1_CPU_FLAGS}")
set(CMAKE_ASM_FLAGS_INIT "${_PI1_CPU_FLAGS}")
set(CMAKE_EXE_LINKER_FLAGS_INIT "${_PI1_CPU_FLAGS}")

set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)

if(DEFINED PI_SYSROOT AND NOT PI_SYSROOT STREQUAL "")
    set(CMAKE_SYSROOT "${PI_SYSROOT}")
    set(CMAKE_FIND_ROOT_PATH "${PI_SYSROOT}")
    set(ENV{PKG_CONFIG_SYSROOT_DIR} "${PI_SYSROOT}")
    set(ENV{PKG_CONFIG_LIBDIR} "${PI_SYSROOT}/opt/vc/lib/pkgconfig:${PI_SYSROOT}/usr/lib/arm-linux-gnueabihf/pkgconfig:${PI_SYSROOT}/usr/lib/pkgconfig:${PI_SYSROOT}/usr/share/pkgconfig")
    set(ENV{PKG_CONFIG_PATH} "")
endif()

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
