// The frames each Mesen console publishes: the hash of the frame a core last published over its first blocks, as FNV-1a
// over the dimensions and the pixels. The video path that reuses its buffers is held to the bytes it produced before
// that change, recorded at 903f2371 (the parent of the commit that made a frame's buffers reusable). Parity is audio
// plus integer state, so without this a change to RenderedFrame, VideoDecoder or a PPU's frame plumbing would be read,
// not checked. The hashes are checked on every platform.
//
// The GBA section needs a ROM no public repo carries and SKIPs without it.
//
// Moved from RetroPlug's SystemNode.test.cpp (part 3b-4); the Game Boy row stays with SameBoy.

#include <cstdint>
#include <memory>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "MesenBlockDrive.hpp"
#include "MesenTestRoms.hpp"
#include "system/SystemBase.hpp"
#include "system/mesen/MesenGbaSystem.hpp"
#include "system/mesen/MesenNesSystem.hpp"
#include "system/mesen/MesenSmsSystem.hpp"
#include "testing/SystemTwin.hpp"

using namespace mesentest;
using rp::testing::Lanes;

namespace {

// A hash of a frame's bytes, dimensions included, as FNV-1a. The frame the core last published is what a host reads.
std::uint64_t frameHash(SystemBase& core) {
    FrameBufferTriple* fb = core.framebuffer();
    REQUIRE(fb != nullptr);
    std::vector<std::uint32_t> pixels(static_cast<std::size_t>(fb->width()) * fb->height());
    REQUIRE(fb->readInto(pixels.data(), static_cast<std::uint32_t>(pixels.size())));
    std::uint64_t hash = 1469598103934665603ull;
    const auto mix = [&hash](const void* bytes, std::size_t size) {
        const auto* p = static_cast<const std::uint8_t*>(bytes);
        for (std::size_t i = 0; i < size; ++i) {
            hash ^= p[i];
            hash *= 1099511628211ull;
        }
    };
    const std::uint32_t dims[2] = {fb->width(), fb->height()};
    mix(dims, sizeof dims);
    mix(pixels.data(), pixels.size() * sizeof(std::uint32_t));
    return hash;
}

// `blocks` real blocks on `core`, the hash of the frame the core published in each.
std::vector<std::uint64_t> frameHashes(SystemBase& core, int blocks, std::uint32_t frames = 4096) {
    std::vector<std::uint64_t> hashes;
    Lanes lanes(2, frames);
    for (int b = 0; b < blocks; ++b) {
        wholeBlock(core, frames, {lanes.ptrs[0], lanes.ptrs[1]}, false, NoInput{});
        hashes.push_back(frameHash(core));
    }
    return hashes;
}

}  // namespace

TEST_CASE("each console renders the frames it always has, bit for bit",
          "[mesen][video]") {
    // The video path this stage made reuse its buffers is held to the bytes it produced before the change: these are
    // the frames three consoles publish over their first blocks, recorded at 903f2371 (the parent of the commit that
    // made a frame's buffers reusable) and equal after it. Parity is audio plus integer state, so without this a
    // change to RenderedFrame, VideoDecoder or a PPU's frame plumbing would be read, not checked.
    SECTION("NES") {
        auto core = nes(1, 0);
        const std::vector<std::uint64_t> got = frameHashes(*core, 3);
        INFO("NES: " << got[0] << ", " << got[1] << ", " << got[2]);
        CHECK(got == std::vector<std::uint64_t>{14252490387203307000ull, 14252490387203307000ull,
                                               14252490387203307000ull});
    }
    SECTION("Master System") {
        auto core = sms(1);
        const std::vector<std::uint64_t> got = frameHashes(*core, 3);
        INFO("SMS: " << got[0] << ", " << got[1] << ", " << got[2]);
        CHECK(got == std::vector<std::uint64_t>{16816052646246439624ull, 16816052646246439624ull,
                                               668230188373870873ull});
    }
    SECTION("GBA") {
        // A sibling fixture, so this SKIPs, counted, on a run without one (as CI's) rather than passing silently.
        const auto rom = resourceFixture("/roms/nanoloop287d.gba");
        if (rom.empty()) SKIP("the GBA fixture ROM is absent from the resources tree");
        auto core = std::make_unique<MesenGbaSystem>(1, MesenGbaConfig{}, rom);
        core->onActivate(kRate);
        const std::vector<std::uint64_t> got = frameHashes(*core, 3);
        INFO("GBA: " << got[0] << ", " << got[1] << ", " << got[2]);
        CHECK(got == std::vector<std::uint64_t>{3100562949282106931ull, 3100562949282106931ull,
                                               2667698829920294451ull});
    }
}
