# The Mesen pack built on its own, against RetroPlug's pack SDK (RetroPlug's docs/downloadable-packs-part3-design.md):
# tools/fetch-sdk.sh fetches the SDK sdk.json pins, and tools/ci.sh configures this file with RetroPlugSDK_DIR set to
# its cmake/ folder. In a RetroPlug checkout, which mounts this repo at packages/mesen, RetroPlug's own configure adds
# native/ directly and never reads this file.
cmake_minimum_required(VERSION 3.27...3.31)  # 3.27: what RetroPlug's root requires; it also sets CMP0091 NEW

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type (Release, Debug, RelWithDebInfo, MinSizeRel)" FORCE)
endif()

project(retroplug-mesen LANGUAGES C CXX)

# The compiler this build uses, for tools/ci.sh's check against the SDK's (the parity baselines are one compiler's
# bytes).
file(WRITE "${CMAKE_BINARY_DIR}/compiler.txt" "${CMAKE_CXX_COMPILER_ID} ${CMAKE_CXX_COMPILER_VERSION}")

find_package(RetroPlugSDK REQUIRED CONFIG)
# native/CMakeLists.txt: the core, the retroplug-mesen library, retroplug-mesen-test and retroplug-mesen-pack (with
# its -archive), staged at build/packs/mesen/<version>/ as RetroPlug's build stages it.
retroplug_package(mesen DIR "${CMAKE_CURRENT_SOURCE_DIR}")
