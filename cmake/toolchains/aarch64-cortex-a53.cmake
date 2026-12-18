# Cross toolchain: an x86_64 Linux host building the pack for the aarch64 handheld (Cortex-A53, muOS) with Ubuntu's
# cross gcc-13 (g++-13-aarch64-linux-gnu) and its arm64 libc (libc6-dev-arm64-cross), as CI's linux-arm64 leg builds
# with gcc 13. No sysroot beyond that: the pack's module links nothing but libc, libm, libgcc_s and libstdc++. The cross
# libc's headers are the host distro's (glibc 2.39 on Ubuntu 24.04), so tools/cross-build.sh holds the module to muOS's
# glibc 2.38 (tools/check-glibc-floor.sh). tools/cross-build.sh passes this file; README, The local cross path.
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)
set(CMAKE_C_COMPILER aarch64-linux-gnu-gcc-13)
set(CMAKE_CXX_COMPILER aarch64-linux-gnu-g++-13)

# Libraries and headers from the cross root only; programs (node, the host's tools) from the host. The SDK's package
# config is named by RetroPlugSDK_DIR, so packages are searched both ways.
set(CMAKE_FIND_ROOT_PATH /usr/aarch64-linux-gnu)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE BOTH)

# The A53's in-order pipeline, at ARMv8.0-A: no LSE atomics, which the A53 lacks.
string(APPEND CMAKE_C_FLAGS_INIT " -mcpu=cortex-a53")
string(APPEND CMAKE_CXX_FLAGS_INIT " -mcpu=cortex-a53")
