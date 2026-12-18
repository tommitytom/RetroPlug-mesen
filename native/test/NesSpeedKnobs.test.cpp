// The NES core's two speed knobs (docs/handheld-perf-design.md section 3.1): video Fast holds only on a mapper the
// fast-video allowlist names, any other cart runs exact whatever the knob says, and both knobs are live. What each knob
// does to the picture and the sound is NesFastVideo.test.cpp's and NesTriangleHold.test.cpp's.

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "system/DebugTarget.hpp"
#include "system/SystemTypes.hpp"
#include "system/mesen/MesenNesConfig.hpp"
#include "system/mesen/MesenNesSystem.hpp"

#ifndef RP_BLIPTOASTER_ROM_PATH
#error "RP_BLIPTOASTER_ROM_PATH must be defined (test/roms/bliptoaster.nes)"
#endif

namespace {

std::vector<std::uint8_t> readRom(const char* path) {
    std::FILE* f = std::fopen(path, "rb");
    REQUIRE(f != nullptr);
    std::fseek(f, 0, SEEK_END);
    const long n = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    REQUIRE(n > 0);
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(n));
    REQUIRE(std::fread(bytes.data(), 1, bytes.size(), f) == bytes.size());
    std::fclose(f);
    return bytes;
}

// A minimal iNES image on mapper 4 (MMC3, whose IRQ counts PPU A12 edges, so it is not on the allowlist): 32 KB of PRG
// that is NOPs and a `JMP $E000` at $E000 (the fixed last bank, PRG offset $6000), every vector at $E000, and 8 KB of
// blank CHR.
std::vector<std::uint8_t> mmc3Rom() {
    std::vector<std::uint8_t> rom(16 + 2 * 0x4000 + 0x2000, 0);
    const std::uint8_t header[8] = {'N', 'E', 'S', 0x1A, 2, 1, 0x40, 0x00};
    std::memcpy(rom.data(), header, sizeof(header));
    std::uint8_t* prg = rom.data() + 16;
    std::fill(prg, prg + 0x8000, std::uint8_t{0xEA});
    prg[0x6000] = 0x4C;
    prg[0x6001] = 0x00;
    prg[0x6002] = 0xE0;
    for (int v = 0x7FFA; v < 0x8000; v += 2) {
        prg[v] = 0x00;
        prg[v + 1] = 0xE0;
    }
    return rom;
}

std::unique_ptr<MesenNesSystem> build(std::vector<std::uint8_t> rom, NesVideo video, NesTriangle triangle) {
    MesenNesConfig cfg;
    cfg.video = static_cast<std::uint32_t>(video);
    cfg.triangle = static_cast<std::uint32_t>(triangle);
    auto sys = std::make_unique<MesenNesSystem>(1, cfg, std::move(rom));
    sys->onActivate(48000.0);
    REQUIRE(sys->activated());
    return sys;
}

void runBlocks(MesenNesSystem& s, int blocks) {
    std::vector<float> l(512), r(512);
    float* lanes[2] = {l.data(), r.data()};
    AudioBlockInfo info{};
    info.frames = 512;
    info.sampleRate = 48000.0;
    for (int b = 0; b < blocks; ++b) {
        s.setBlockLanes(2);
        s.prepareForBlock(info);
        while (s.stepIfBelowTarget(info.frames)) {
        }
        s.finishBlock(info, lanes, 2);
    }
}

constexpr std::uint32_t kExact = 0;
constexpr std::uint32_t kFast = static_cast<std::uint32_t>(NesVideo::Fast);
constexpr std::uint32_t kHold = static_cast<std::uint32_t>(NesTriangle::Hold);

}  // namespace

TEST_CASE("the fast-video allowlist is the mappers whose IRQ does not count PPU fetches, and MMC5", "[nes][speed-knobs]") {
    for (int id : {0, 2, 3, 5, 7, 19, 24, 26, 30, 69, 85}) {
        INFO("mapper " << id);
        CHECK(MesenNesSystem::fastVideoMapperAllowed(static_cast<std::uint16_t>(id)));
    }
    for (int id : {1, 4, 9, 10, 64, 118, 119, 206}) {
        INFO("mapper " << id);
        CHECK_FALSE(MesenNesSystem::fastVideoMapperAllowed(static_cast<std::uint16_t>(id)));
    }
}

TEST_CASE("video Fast reaches the PPU's config on an allowlisted cart, live both ways", "[nes][speed-knobs]") {
    auto sys = build(readRom(RP_BLIPTOASTER_ROM_PATH), NesVideo::Fast, NesTriangle::Exact);  // FME-7, mapper 69
    CHECK(sys->fastVideoActive());
    runBlocks(*sys, 4);
    sys->setVideo(kExact);
    CHECK_FALSE(sys->fastVideoActive());
    CHECK(sys->config().video == kExact);
    sys->setVideo(kFast);
    CHECK(sys->fastVideoActive());
    CHECK(sys->config().video == kFast);
    runBlocks(*sys, 4);
}

TEST_CASE("fastVideoActive reports what the PPU runs: exact while the Mesen debugger is attached",
          "[nes][speed-knobs]") {
    // The PPU turns fast video off under the debugger, so breakpoints, traces and the event viewer see the stock PPU;
    // the knob stays Fast. (The other PPU that refuses it, an HD pack's, needs a pack on disk.)
    auto sys = build(readRom(RP_BLIPTOASTER_ROM_PATH), NesVideo::Fast, NesTriangle::Exact);
    CHECK(sys->fastVideoActive());
    runBlocks(*sys, 30);
    REQUIRE(sys->videoFrameCounts()[0] > 0);  // it ran lite frames
    sys->debugTarget()->beginProfile();       // attaches Mesen's debugger
    CHECK_FALSE(sys->fastVideoActive());
    CHECK(sys->config().video == kFast);
    runBlocks(*sys, 4);  // the frame in progress was planned before the attach
    const auto lite = sys->videoFrameCounts()[0];
    runBlocks(*sys, 30);
    CHECK(sys->videoFrameCounts()[0] == lite);
}

TEST_CASE("a cart on a mapper off the allowlist runs exact under video Fast, built so or switched live",
          "[nes][speed-knobs]") {
    auto sys = build(mmc3Rom(), NesVideo::Fast, NesTriangle::Exact);
    CHECK(sys->config().video == kFast);  // the knob is kept: it is the cart that refuses it
    CHECK_FALSE(sys->fastVideoActive());
    runBlocks(*sys, 8);
    sys->setVideo(kExact);
    sys->setVideo(kFast);
    CHECK_FALSE(sys->fastVideoActive());
}

TEST_CASE("the triangle knob is live and value-guarded", "[nes][speed-knobs]") {
    auto sys = build(readRom(RP_BLIPTOASTER_ROM_PATH), NesVideo::Exact, NesTriangle::Hold);
    CHECK(sys->config().triangle == kHold);
    CHECK(sys->triangleHoldActive());
    sys->setTriangle(kExact);
    CHECK(sys->config().triangle == kExact);
    CHECK_FALSE(sys->triangleHoldActive());
    sys->setTriangle(kHold);
    CHECK(sys->triangleHoldActive());
    sys->setTriangle(kExact);
    CHECK(sys->config().triangle == kExact);
    CHECK_FALSE(sys->triangleHoldActive());
    runBlocks(*sys, 2);
}
