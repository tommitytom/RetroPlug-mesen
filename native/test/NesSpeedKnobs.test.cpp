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
