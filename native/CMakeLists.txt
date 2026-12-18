# The Mesen pack's native half (docs/modular-graph-phase-f2-design.md section 2): the NES, GBA and SMS/GG cores over the
# vendored `mesen` library, their configs, the global init and the NES debug session, the video and audio devices, the
# shared block tail, the emulated N8 FIFO and its reliable link role, the SMS sync role, the consoles' button tables and
# ROM gates, the three build functions their nodes' requests carry (rp.host.systems/3), and the three node types. Added
# by retroplug_package(mesen), from this repo's root CMakeLists.txt against the pack SDK.
#
# It builds on the system package's contract and on the node SDK, and declares the n8-wire package: NesN8FifoRole speaks
# BlipToaster's reliable link (transport/N8ReliableLink.hpp) from the cart's side, and rp.mesen.nes's expansion-volume
# bounds are that package's too (n8wire/ExpansionVolume.hpp), so the emulated chip and the real cart's register are
# set from one range. Neither the N8 pack nor this one declares the other: the wire is what a real cart and the emulated
# FIFO share, so it is nobody's own.
#
# Its include root is src/, and the include paths keep their text: "system/mesen/MesenNesSystem.hpp" and
# "debug/Cc65DbgParser.hpp" are what the sources and the engine's tests spell.

# --- mesen: the emulator, ../deps/mesen (SourMesen/Mesen2 with RetroPlug's marked edits; ../AGENTS.md). Its binary dir
# is build/deps/mesen, where it was when the root added it (tools/build-all-consoles.sh reads libmesen.a there).
# This file runs inside retroplug_package()'s variable scope (cmake/packages.cmake), so what the core reads is a cache
# entry: the switches below reach the subdirectory and a -D still overrides them.
#
# The consoles RetroPlug never runs are compiled out (../deps/mesen/CMakeLists.txt): the Super Nintendo with the Game
# Boy (Super Game Boy couples them), the PC Engine and the WonderSwan. These are cache defaults, so only a configure
# that passes -D...=ON builds the rest (tools/build-all-consoles.sh, which proves that side). NES, GBA and SMS are
# always built.
set(MESEN_ENABLE_SNES OFF CACHE BOOL "Build Mesen's Super Nintendo and Game Boy cores")
set(MESEN_ENABLE_PCE OFF CACHE BOOL "Build Mesen's PC Engine core")
set(MESEN_ENABLE_WS OFF CACHE BOOL "Build Mesen's WonderSwan core")
# LTO on the core: about 10% faster on the Cortex-A53 handheld, but it costs the dev loop dearly. Its objects (288 with
# the consoles above compiled out, 426 with them all on) become LTO bitcode, and every binary that links the static
# library (the pack's module and this repo's test binaries) re-runs codegen over all of them at every
# link. Changing a single .cpp measured 1m05s wall / 26m51s CPU with it on, and 2s wall / ~9s CPU with it off (32
# threads), before the compile-out, at nine links over 426 objects: the compile is one file either way, the rest is
# full LTO links. So it is off in the dev loop, and this repo's ci.yml sets RETROPLUG_MESEN_LTO=1 in the environment for
# a tag's (release) build, where tools/ci.sh passes -DRETROPLUG_MESEN_LTO=ON (../deps/mesen/CMakeLists.txt applies it;
# ../AGENTS.md has the rule).
option(RETROPLUG_MESEN_LTO "LTO the Mesen core (~10% faster, much slower links; on for releases)" OFF)

# --- PGO for the core and this package's wrapper (RETROPLUG_PGO; README, PGO), GCC only, off by default. One build
# directory, two phases, which tools/pgo-build.sh drives:
#   gen: compile mesen and retroplug-mesen with profile counters; tools/pgo/train.ts runs the pack on the SDK's
#        retroplug-cli, and each object's .gcda is written beside it when the CLI exits.
#   use: recompile them with that profile. -fprofile-partial-training keeps code the training never ran (other mappers,
#        other regions) at its normal optimisation instead of optimising it for size on a zero count.
# The flags also go on the link line of every binary that links the two archives (the pack's module, the test binary):
# in gen that is where libgcov comes from, and under RETROPLUG_MESEN_LTO the profile is read at compile time (it rides
# in the bitcode) while lto1 needs the same flags at link time so the profile-driven passes run there, so the two
# compose. Only ci.yml's linux-arm64 release leg and tools/cross-build.sh turn it on.
set(RETROPLUG_PGO "off" CACHE STRING "PGO for the Mesen core and the pack's wrapper: off | gen | use (GCC only)")
set_property(CACHE RETROPLUG_PGO PROPERTY STRINGS off gen use)
string(TOLOWER "${RETROPLUG_PGO}" _rp_mesen_pgo)
set(_rp_mesen_pgo_flags "")
if(NOT _rp_mesen_pgo STREQUAL "off")
    if(NOT CMAKE_C_COMPILER_ID STREQUAL "GNU" OR NOT CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        message(FATAL_ERROR "RETROPLUG_PGO=${RETROPLUG_PGO} needs GCC, but this configure uses C "
                            "'${CMAKE_C_COMPILER_ID}' and C++ '${CMAKE_CXX_COMPILER_ID}': configure with GCC, or leave "
                            "RETROPLUG_PGO off")
    endif()
    if(_rp_mesen_pgo STREQUAL "gen")
        # single: plain counters. The training session steps one core on one thread, so none is lost, and they are
        # cheaper than atomic ones.
        set(_rp_mesen_pgo_flags -fprofile-generate -fprofile-update=single)
    elseif(_rp_mesen_pgo STREQUAL "use")
        # correction: tolerate the counters' lossy sums. missing-profile: every other object on a consumer's link line
        # has no profile, which is expected.
        set(_rp_mesen_pgo_flags -fprofile-use -fprofile-correction -fprofile-partial-training -Wno-missing-profile)
    else()
        message(FATAL_ERROR "RETROPLUG_PGO must be off, gen or use (got '${RETROPLUG_PGO}')")
    endif()
    message(STATUS "RETROPLUG_PGO ${_rp_mesen_pgo}: ${_rp_mesen_pgo_flags}")
endif()
# The phase on one target: PRIVATE compile options carry the counters (gen) or the profile read (use); INTERFACE link
# options put the same flags on every binary that links it.
function(rp_mesen_pgo_target target)
    if(_rp_mesen_pgo_flags)
        target_compile_options(${target} PRIVATE ${_rp_mesen_pgo_flags})
        target_link_options(${target} INTERFACE ${_rp_mesen_pgo_flags})
    endif()
endfunction()

# --- The core and the wrapper are -fPIC archives with default visibility, linked into the pack's module, which exports
# its entry and nothing else (the SDK's version script). GCC still compiles every out-of-line function in them as one
# the loader could interpose, so it never inlines one into another function, LTO or not: on the Cortex-A53 handheld the
# PPU's per-dot path called NesConsole::GetNesConfig and EmuSettings::GetNesConfig out of line, which the same code
# linked statically into an executable inlines, and PGO, whose gain is mostly inlining the hot calls, made the module no
# faster. Nothing can interpose a symbol the module does not export, so this only tells the compiler so; visibility,
# and so typeinfo, stay as they are.
function(rp_mesen_no_interposition target)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND NOT WIN32)
        target_compile_options(${target} PRIVATE -fno-semantic-interposition)
    endif()
endfunction()

add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../deps/mesen ${CMAKE_BINARY_DIR}/deps/mesen)
rp_mesen_pgo_target(mesen)
rp_mesen_no_interposition(mesen)

# --- retroplug-mesen: the rp_mesen_package entry and rp.mesen.nes / .gba / .sms
# (src/system/mesen/MesenNode.cpp), over the three systems and their build functions (src/system/mesen/MesenBackend.cpp).
retroplug_package_library(retroplug-mesen
    ${CMAKE_CURRENT_SOURCE_DIR}/src/system/mesen/MesenNesSystem.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/system/mesen/MesenGlobalInit.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/system/mesen/MesenNesDebugSession.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/system/mesen/MesenVideoDevice.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/system/mesen/MesenGbaSystem.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/system/mesen/MesenSmsSystem.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/system/mesen/roles/NesN8FifoRole.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/system/mesen/roles/SmsSyncRole.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/system/mesen/MesenBackend.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/src/system/mesen/MesenNode.cpp)
target_include_directories(retroplug-mesen PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(retroplug-mesen
    PUBLIC  retroplug-system    # SystemBase, the capability interfaces, the build request, the host's system services
            retroplug-node-sdk  # graph/node.hpp, the authoring layer SystemNode instantiates
            retroplug-n8-wire   # transport/N8ReliableLink.hpp (NesN8FifoRole), n8wire/ExpansionVolume.hpp's range
            mesen)              # deps/mesen: the emulator, and the headers MesenBlockOps and MesenBoot include
rp_mesen_pgo_target(retroplug-mesen)
rp_mesen_no_interposition(retroplug-mesen)

# --- the pack's test binary (cmake/test-binary.cmake), built by name; sources resolve against this directory.

# Guards what the three consoles compute without an Engine: the NES APU's flush window, the per-channel taps and the
# stereo-mod pins re-summing to the mix, the emulated N8 FIFO (its byte scheduling, the Edio status protocol, and the
# reliable-link role n8-wire's sender talks to), the NES and SMS teardown survival, the SMS/GG boot, visible geometry
# and PSG, the GBA's firmware choice and block triad, the shared drain tail, and Mesen's own shared pieces this fork
# patches for the block thread. Every case builds its core (or its role) directly, so this binary links no shell target;
# the sender's half of the reliable link is the N8 pack's own test binary's. Run by tools/ci.sh.
# Its ROMs are this repo's own copies (test/roms/).
#
# It also holds the cases a Mesen node or core is the subject of, built directly or through the SDK's node rig: the
# audio ring and the block thread's allocation promise, the tap, the ingress queues, the frames each console publishes,
# the descriptors read against this package's TS (the settings oracle), the capabilities, the re-rate, the speed knobs,
# fast video and triangle hold held to the stock core by twin cores (NesTwin.hpp), and the pack's licence. The GBA
# cases need a ROM no public repo carries (nanoloop), read from RETROPLUG_RESOURCES_DIR, and SKIP without it.
#
# The TS the settings oracle reads: this package's own, globbed so a new file joins the list (written only when its
# content changed, and read at run time, so it recompiles nothing). Test files stay out: an enum declared in one is a
# fixture, not the label list a knob takes.
get_filename_component(_rp_mesen_root "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
file(GLOB_RECURSE _rp_mesen_settings_ts CONFIGURE_DEPENDS "${_rp_mesen_root}/ts/*.ts")
set(_rp_mesen_settings_ts_sources "")
foreach(_rp_mesen_ts_file IN LISTS _rp_mesen_settings_ts)
    if(_rp_mesen_ts_file MATCHES "/ts/test/" OR _rp_mesen_ts_file MATCHES "\\.test\\.ts$")
        continue()
    endif()
    list(APPEND _rp_mesen_settings_ts_sources "${_rp_mesen_ts_file}")
endforeach()
list(SORT _rp_mesen_settings_ts_sources)
list(JOIN _rp_mesen_settings_ts_sources "\n" _rp_mesen_settings_ts_text)
set(_rp_mesen_settings_ts_list "${CMAKE_CURRENT_BINARY_DIR}/settings-ts.txt")
file(CONFIGURE OUTPUT "${_rp_mesen_settings_ts_list}" CONTENT "${_rp_mesen_settings_ts_text}\n")

retroplug_add_test_binary(
    NAME     retroplug-mesen-test
    SOURCES  test/NesApuLatency.test.cpp         # runtime NES APU flush window (live apuLatencyMs knob)
             test/NesN8FifoTiming.test.cpp       # host MIDI-in keeps its intra-block offset into the N8 FIFO
             test/NesEverdriveFifo.test.cpp      # Edio status protocol leaves no stale byte to desync MIDI parsing
             test/NesStems.test.cpp              # NES stereo-mod pins re-sum to the mix (spec/10 step 5)
             test/NesTeardown.test.cpp           # the NES twin of SMS's construct/destruct guard
             test/NesStorage.test.cpp            # the NES's emulated SD card is its storage (folder and label)
             test/SmsAudio.test.cpp              # SMS/GG boot, visible geometry, non-silent PSG, teardown survival
             test/GbaFirmware.test.cpp           # each GBA system loads ITS bios, not whichever landed last
             test/GbaAudio.test.cpp              # the GBA block triad terminates and fills a block
             test/MesenBlockOps.test.cpp         # the shared drain tail blanks a short ring
             test/MesenShared.test.cpp           # ClearState's empty state, and the notification dispatch's copy
             test/N8ReliableLink.test.cpp        # the emulated cart FIFO's side of the reliable link
             test/MesenAudioRing.test.cpp        # the audio ring, the drains and the first block allocate nothing
             test/NesTap.test.cpp                # the tap is a NES's capability, armed live and kept to one block
             test/MesenIngress.test.cpp          # the ingress queues' bounds, the press queue and the stray byte
             test/MesenFrames.test.cpp           # each console's published frames, by FNV-1a hash
             test/MesenDescriptors.test.cpp      # the nodes' flags, schemas, ranges and the one expansion volume
             test/MesenCapabilities.test.cpp     # memory(), sram() and rom() against the core and the ROM file
             test/NesRerate.test.cpp             # a NES re-rated to 44.1 kHz renders what one built there renders
             test/MesenPackLicence.test.cpp      # the staged pack carries Mesen's GPL text
             test/MesenNodes.test.cpp            # a Mesen node renders, applies its settings and params as its core does
             test/MesenRenderThreads.test.cpp    # a render on a reused or a parallel thread equals a direct run
             test/NesSpeedKnobs.test.cpp         # the speed knobs reach the core, live; the fast-video mapper allowlist
             test/NesTriangleHold.test.cpp       # the triangle hold: exact while it plays notes, bounded when parked
             test/NesFastVideo.test.cpp          # fast video against the stock PPU, picture and PCM, every build
             test/NesHeldButtons.test.cpp        # a held button survives a live change to a setting no device reads
    LIBS     retroplug-mesen                    # the consoles, their roles, and mesen's own headers
             retroplug-testing-allocator        # CountingAllocator, and LinkRomModel.hpp through it: the ROM's link rules
             retroplug-testing-node-rig         # the SDK's node rig: the descriptors read through a GraphHost
             retroplug-testing-deterministic    # every core powers on in a fixed state (two identical agree)
    DEFS     RP_ROMS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../test/roms"  # NesTwin.hpp reads every BlipToaster build there
             RP_BLIPTOASTER_ROM_PATH="${CMAKE_CURRENT_SOURCE_DIR}/../test/roms/bliptoaster.nes"
             RP_SMS_ROM_PATH="${CMAKE_CURRENT_SOURCE_DIR}/../test/roms/smsggdj_v0_45.sms"
             RP_GG_ROM_PATH="${CMAKE_CURRENT_SOURCE_DIR}/../test/roms/smsggdj_v0_45.gg"
             RP_SETTINGS_TS_LIST="${_rp_mesen_settings_ts_list}"  # the TS the settings oracle reads, written above
             RP_SETTINGS_TS_ROOT="${_rp_mesen_root}"              # and the root its repo-relative names resolve against
             RP_MESEN_PACK_DIR="$<TARGET_PROPERTY:retroplug-mesen-pack,RP_PACK_DIR>")  # MesenPackLicence reads it
# Linking the determinism object turns RETROPLUG_DETERMINISTIC on for every file of the binary, the first eleven too.
add_dependencies(retroplug-mesen-test retroplug-mesen-pack)  # the staged folder the licence case reads

# --- retroplug-mesen-pack: the same entry built as a pack (cmake/packs.cmake), staged at
# build/packs/mesen/<version>/ from ../pack.json. Built by name, or by what loads it: retroplug-packs-test boots a NES
# through it and holds its PCM to this package's static build. The pack carries its native module and its app,
# consoles and ui halves (docs/downloadable-packs-m5b-plan.md): the folder's pack.json is written by the halves
# build, not at configure.
retroplug_pack(mesen TS_HALVES)
