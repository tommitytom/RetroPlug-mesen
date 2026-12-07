// The Mesen audio path and the block thread's allocation promise on the three Mesen consoles, each core built directly:
//
//   * MesenAudioDevice, the fixed ring a core collects its audio in: fill, drain, wrap, resize and drop, and a warm
//     ring allocating nothing;
//   * a core's drain, with the ring already holding what the block drains, at every ragged block size;
//   * a warmed core's whole block (host input staged inside the window, emulation included);
//   * a freshly built core's first block, which costs the boot savestate and nothing else;
//   * re-activation growing the ring, and a core sized to the plan it was built by;
//   * the boot cost per console, a hidden bench (not a check).
//
// The GBA sections need a ROM no public repo carries (nanoloop, read from RETROPLUG_RESOURCES_DIR) and SKIP without it.
//
// Moved from RetroPlug's SystemNode.test.cpp (part 3b-4).

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "MesenBlockDrive.hpp"
#include "MesenTestRoms.hpp"
#include "graph/CountingAllocator.hpp"
#include "system/SystemBase.hpp"
#include "system/SystemBuild.hpp"
#include "system/mesen/MesenAudioDevice.hpp"
#include "system/mesen/MesenBackend.hpp"
#include "system/mesen/MesenGbaConfig.hpp"
#include "system/mesen/MesenGbaSystem.hpp"
#include "system/mesen/MesenNesConfig.hpp"
#include "system/mesen/MesenNesSystem.hpp"
#include "system/mesen/MesenSmsConfig.hpp"
#include "system/mesen/MesenSmsSystem.hpp"
#include "testing/SystemTwin.hpp"

using namespace mesentest;
using rp::testing::info;
using rp::testing::Lanes;

TEST_CASE("a Mesen audio ring keeps a block in fixed storage, draining, wrapping and growing without allocating",
          "[mesen][audio-ring][alloc]") {
    // One PlayBuffer can never carry more than Mesen's own output buffer holds, and a core built outside a plan
    // defaults to SystemBase's plan size, the engine's default maximum block (a node hands its own in at activation).
    STATIC_REQUIRE(MesenAudioDevice::kMaxPlayBufferFrames == 0x8000);
    STATIC_REQUIRE(MesenAudioDevice::kDefaultBlockFrames == SystemBase::kDefaultBlockFrames);
    STATIC_REQUIRE(SystemBase::kDefaultBlockFrames == 8192);

    MesenAudioDevice ring;
    CHECK(ring.capacityFrames() == MesenAudioDevice::kDefaultBlockFrames + MesenAudioDevice::kMaxPlayBufferFrames);
    CHECK(ring.availableFrames() == 0);

    // A frame's samples are (n, -n) mod 30000, so a drained frame says where it was written.
    const auto put = [](std::uint32_t first, std::uint32_t count, std::vector<int16_t>& into) {
        into.resize(std::size_t(count) * 2);
        for (std::uint32_t i = 0; i < count; ++i) {
            const auto v = static_cast<std::int16_t>(static_cast<std::int32_t>((first + i) % 30000) - 15000);
            into[i * 2] = v;
            into[i * 2 + 1] = static_cast<std::int16_t>(-v);
        }
    };
    // What `count` drained frames from written index `first` must be, bit for bit (the ring normalises with the same
    // 1/32768). The first frame that is not, or "" when they all are.
    const auto expect = [](std::uint32_t first, std::uint32_t count, const float* got) -> std::string {
        constexpr float kScale = 1.0f / 32768.0f;
        for (std::uint32_t i = 0; i < count; ++i) {
            const auto v = static_cast<std::int32_t>((first + i) % 30000) - 15000;
            if (got[i * 2] != static_cast<float>(v) * kScale || got[i * 2 + 1] != static_cast<float>(-v) * kScale)
                return "frame " + std::to_string(first + i) + ": " + std::to_string(got[i * 2]) + " / " +
                       std::to_string(got[i * 2 + 1]);
        }
        return "";
    };

    std::vector<int16_t> in;
    std::vector<float>   out;

    SECTION("fill, drain, and the frame count the block clock reads") {
        put(0, 5, in);
        ring.PlayBuffer(in.data(), 5, 48000, true);
        CHECK(ring.availableFrames() == 5);
        out.resize(10);
        CHECK(ring.drain(out.data(), 3) == 3);
        CHECK(ring.availableFrames() == 2);
        CHECK(expect(0, 3, out.data()) == "");
        CHECK(ring.drain(out.data(), 8) == 2);
        CHECK(ring.availableFrames() == 0);
        CHECK(expect(3, 2, out.data()) == "");
        CHECK(ring.drain(out.data(), 8) == 0);
    }

    SECTION("wrap: a tail that runs off the end continues at the front") {
        const std::uint32_t capacity = ring.capacityFrames();
        put(0, capacity - 100, in);
        ring.PlayBuffer(in.data(), capacity - 100, 48000, true);
        out.resize(std::size_t(capacity) * 2);
        CHECK(ring.drain(out.data(), 500) == 500);
        CHECK(expect(0, 500, out.data()) == "");
        // The tail now sits 100 frames short of the end, so this write crosses it: 100 frames at the end, 500 at the
        // front, over the space the drain just freed.
        put(capacity - 100, 600, in);
        ring.PlayBuffer(in.data(), 600, 48000, true);
        CHECK(ring.availableFrames() == capacity);
        CHECK(ring.drain(out.data(), capacity - 100) == capacity - 100);
        CHECK(expect(500, capacity - 600, out.data()) == "");
        CHECK(expect(capacity - 100, 100, out.data() + std::size_t(capacity - 600) * 2) == "");
        // The drain crosses the end 400 frames in: those 400 values sit at the front of the ring, where the write's
        // second half put them, and are read by the drain's second range.
        CHECK(expect(capacity, 400, out.data() + std::size_t(capacity - 500) * 2) == "");
        CHECK(ring.availableFrames() == 100);
        // And the rest of the write, which the drain above did not reach.
        CHECK(ring.drain(out.data(), 100) == 100);
        CHECK(expect(capacity + 400, 100, out.data()) == "");
        CHECK(ring.availableFrames() == 0);
    }

    SECTION("a resize on re-activation keeps what the ring holds") {
        put(0, 7, in);
        ring.PlayBuffer(in.data(), 7, 48000, true);
        ring.reserveAudio(65536);  // a host grew its block: the node re-activates and the ring learns the new maximum
        CHECK(ring.capacityFrames() == 65536 + MesenAudioDevice::kMaxPlayBufferFrames);
        CHECK(ring.availableFrames() == 7);
        out.resize(14);
        CHECK(ring.drain(out.data(), 7) == 7);
        CHECK(expect(0, 7, out.data()) == "");
        // Growth only, and a smaller request is not a shrink.
        ring.reserveAudio(1);
        CHECK(ring.capacityFrames() == 65536 + MesenAudioDevice::kMaxPlayBufferFrames);
    }

    SECTION("a resize while the queued frames wrap keeps them, in order") {
        // The re-activation copy has two ranges to move (the tail before the end and the head after it). The section
        // above grows a queue whose head is 0, so only the first runs; this one wraps first, then grows.
        const std::uint32_t capacity = ring.capacityFrames();
        put(0, capacity - 100, in);
        ring.PlayBuffer(in.data(), capacity - 100, 48000, true);
        out.resize(std::size_t(capacity) * 2);
        CHECK(ring.drain(out.data(), 500) == 500);  // head moves 500 frames into the buffer
        put(capacity - 100, 600, in);
        ring.PlayBuffer(in.data(), 600, 48000, true);  // wraps: the queue now starts 500 in and continues at the front
        CHECK(ring.availableFrames() == capacity);
        ring.reserveAudio(65536);  // larger than the current capacity, so the frames are copied out of the ring
        CHECK(ring.capacityFrames() == 65536 + MesenAudioDevice::kMaxPlayBufferFrames);
        CHECK(ring.availableFrames() == capacity);
        std::vector<float> all(std::size_t(capacity) * 2);
        CHECK(ring.drain(all.data(), capacity) == capacity);
        // What was queued before the wrap, then the write that wrapped, still in arrival order and bit for bit.
        CHECK(expect(500, capacity - 600, all.data()) == "");
        CHECK(expect(capacity - 100, 600, all.data() + std::size_t(capacity - 600) * 2) == "");
        CHECK(ring.availableFrames() == 0);
    }

    SECTION("a write past capacity drops the newest and counts them") {
        // The drop policy is unreachable in production, so the ring asserts when it happens (a debug build): it is only
        // holdable where that assert is compiled out, which is every configured build here but a debug one.
#ifndef NDEBUG
        SKIP("a debug build asserts on the overflow this provokes");
#endif
        const std::uint32_t capacity = ring.capacityFrames();
        put(0, capacity, in);
        ring.PlayBuffer(in.data(), capacity, 48000, true);
        put(capacity, 5, in);
        ring.PlayBuffer(in.data(), 5, 48000, true);
        CHECK(ring.overflowFrames() == 5);
        CHECK(ring.availableFrames() == capacity);
        out.resize(std::size_t(capacity) * 2);
        CHECK(ring.drain(out.data(), capacity) == capacity);
        // What was already queued survived in order; the five frames that did not fit are gone, not wrapped over it.
        CHECK(expect(0, capacity, out.data()) == "");
    }

    SECTION("a warm ring allocates nothing to write or drain") {
        std::array<int16_t, 1024 * 2>  chunk{};
        std::array<float, 8192 * 2>    dest{};
        for (int i = 0; i < int(chunk.size()); ++i) chunk[std::size_t(i)] = static_cast<std::int16_t>(i);
        rp::test::beginCountingAllocations();
        for (int b = 0; b < 64; ++b) {
            ring.PlayBuffer(chunk.data(), 1024, 48000, true);
            ring.drain(dest.data(), 1024);
            (void)ring.availableFrames();
        }
        const auto counted = rp::test::endCountingAllocations();
        INFO("ring: " << counted.allocations << " allocations, " << counted.frees << " frees");
        CHECK(counted.allocations == 0);
        CHECK(counted.frees == 0);
    }
}

TEST_CASE("a Mesen core's audio path drains without allocating at every block size",
          "[mesen][alloc]") {
    // The audio path's own promise. Warm, then one block at each ragged size with the ring already holding what the
    // block drains: the drain, the scratches and the tap's rings, with no emulated frame in the window. The step phase
    // is where Mesen's frame plumbing allocates, and it is outside every window here.
    SECTION("NES, mixed") {
        auto core = nes(1, 0);
        core->reserveAudio(8192);  // what a node's activate does with its plan's maximum
        Lanes lanes(2);
        checkRaggedDrainsAreFree(*core, {lanes.ptrs[0], lanes.ptrs[1]});
        CHECK(core->audioRingOverflow() == 0);
    }
    SECTION("NES, tap armed, its pins wired") {
        auto core = nes(1, 1);
        core->reserveAudio(8192);
        Lanes lanes(3);
        // The node points both lanes of a mono stream at its one port buffer.
        std::vector<float*> tap;
        for (std::size_t k = 0; k < 3; ++k) {
            tap.push_back(lanes.ptrs[k]);
            tap.push_back(lanes.ptrs[k]);
        }
        checkRaggedDrainsAreFree(*core, tap);
        CHECK(core->tapOverflow() == 0);
    }
    SECTION("NES, tap armed, driven through the mix") {
        // A split render's boot settle: the tap captures while the block is fanned out as the mix, so finishBlock also
        // drains and discards the tap's rings, a block at a time.
        auto core = nes(1, 1);
        core->reserveAudio(8192);
        Lanes lanes(2);
        checkRaggedDrainsAreFree(*core, {lanes.ptrs[0], lanes.ptrs[1]});
        CHECK(core->tapOverflow() == 0);
        CHECK(core->audioRingOverflow() == 0);
    }
    SECTION("SMS") {
        auto core = sms(1);
        core->reserveAudio(8192);
        Lanes lanes(2);
        checkRaggedDrainsAreFree(*core, {lanes.ptrs[0], lanes.ptrs[1]});
        CHECK(core->audioRingOverflow() == 0);
    }
    SECTION("GBA") {
        // A sibling fixture, so this SKIPs, counted, on a run without one (as CI's) rather than passing silently.
        const auto rom = resourceFixture("/roms/nanoloop287d.gba");
        if (rom.empty()) SKIP("the GBA fixture ROM is absent from the resources tree");
        auto core = std::make_unique<MesenGbaSystem>(1, MesenGbaConfig{}, rom);
        core->onActivate(kRate);
        core->reserveAudio(8192);
        Lanes lanes(2);
        checkRaggedDrainsAreFree(*core, {lanes.ptrs[0], lanes.ptrs[1]});
        CHECK(core->audioRingOverflow() == 0);
    }
}

TEST_CASE("a warmed core's whole block allocates and frees nothing, emulation included",
          "[mesen][alloc]") {
    // The promise's other half: a REAL block, with the step phase in the counted window, so the video frames,
    // controller polls and notifications a block carries are counted too, and with the block's host input staged
    // inside the window (the calls a node's applyInputs makes before the core's prepareForBlock), so what a MIDI run,
    // a byte run and a press burst do to a core's ingress queues is counted rather than assumed. Each core is built
    // directly (as the cases above build theirs), warmed by 4 x 1024 frames and then run at every ragged size, and
    // every core is expected to be free at every size.
    SECTION("NES, mixed") {
        auto core = nes(1, 0);
        core->reserveAudio(8192);  // what a node's activate does with its plan's maximum
        Lanes lanes(2);
        // Every block stages the same 271 non-press bytes (two notes, two clocks, a 7-byte raw run and a 256-byte
        // SysEx), so the twelve the helper runs must have taken exactly that many: presses alone would leave a refused
        // MIDI or raw run invisible.
        const auto bytesBefore = core->acceptedBytes();
        const auto droppedBefore = core->inputDropped();
        checkWholeBlocksAreFree(*core, {lanes.ptrs[0], lanes.ptrs[1]}, NesInput{});
        CHECK(core->audioRingOverflow() == 0);
        CHECK(core->acceptedBytes() - bytesBefore == 12 * (3 + 3 + 1 + 1 + 7 + 256));
        CHECK(core->inputDropped() == droppedBefore);
    }
    SECTION("NES, its reliable link on") {
        // The link's own block-thread work: every message the host sends is framed as the block's emulation reaches its
        // offset (a window entry, a sync ahead of the first frame, a re-send when one is due), and the 256-byte SysEx,
        // longer than a frame can carry, is dropped by the link's framing: its bytes never reach the ROM, which is why
        // the run is in the accepted count below but not in the frames sent.
        auto core = linkedNes(1);
        core->reserveAudio(8192);
        Lanes lanes(2);
        const auto bytesBefore = core->acceptedBytes();
        const auto droppedBefore = core->inputDropped();
        checkWholeBlocksAreFree(*core, {lanes.ptrs[0], lanes.ptrs[1]}, NesInput{});
        CHECK(core->acceptedBytes() - bytesBefore == 12 * (3 + 3 + 1 + 1 + 7 + 256));
        CHECK(core->inputDropped() == droppedBefore);
        const auto stats = core->coreTransportStats();
        CHECK(stats.linkFrames > 0);  // the frames really were built and sent, not skipped by a link that stayed off
    }
    SECTION("NES, tap armed, its pins wired") {
        // The tap's own per-block work: the pin blips, the per-stream resamplers and the capture rings, every block.
        auto core = nes(1, 1);
        core->reserveAudio(8192);
        Lanes lanes(3);
        std::vector<float*> tap;
        for (std::size_t k = 0; k < 3; ++k) {
            tap.push_back(lanes.ptrs[k]);
            tap.push_back(lanes.ptrs[k]);
        }
        const auto bytesBefore = core->acceptedBytes();
        const auto droppedBefore = core->inputDropped();
        checkWholeBlocksAreFree(*core, tap, NesInput{});
        CHECK(core->tapOverflow() == 0);
        CHECK(core->acceptedBytes() - bytesBefore == 12 * (3 + 3 + 1 + 1 + 7 + 256));
        CHECK(core->inputDropped() == droppedBefore);
    }
    SECTION("NES, tap armed, driven through the mix") {
        // The narrow host's path (a split routing on a host too narrow for it): the tap captures every block and
        // finishBlock discards it, while the block itself is the mix's. Its drain, the discard, the scratches and the
        // discard's chunking are this section's subject, with a block's host input staged inside the window.
        auto core = nes(1, 1);
        core->reserveAudio(8192);
        Lanes lanes(2);
        const auto bytesBefore = core->acceptedBytes();
        const auto droppedBefore = core->inputDropped();
        checkWholeBlocksAreFree(*core, {lanes.ptrs[0], lanes.ptrs[1]}, NesInput{});
        CHECK(core->audioRingOverflow() == 0);
        CHECK(core->tapOverflow() == 0);
        CHECK(core->acceptedBytes() - bytesBefore == 12 * (3 + 3 + 1 + 1 + 7 + 256));
        CHECK(core->inputDropped() == droppedBefore);
    }
    SECTION("SMS") {
        auto core = sms(1);
        core->reserveAudio(8192);
        Lanes lanes(2);
        // Four levels a block: the transport's own door, which a press-only check would not see landed.
        const auto levelsBefore = core->levelsAccepted();
        const auto droppedBefore = core->inputDropped();
        checkWholeBlocksAreFree(*core, {lanes.ptrs[0], lanes.ptrs[1]}, SmsInput{});
        CHECK(core->levelsAccepted() - levelsBefore == 12 * 4);
        CHECK(core->inputDropped() == droppedBefore);
    }
    SECTION("GBA") {
        // A sibling fixture, so this SKIPs, counted, on a run without one (as CI's) rather than passing silently.
        const auto rom = resourceFixture("/roms/nanoloop287d.gba");
        if (rom.empty()) SKIP("the GBA fixture ROM is absent from the resources tree");
        auto core = std::make_unique<MesenGbaSystem>(1, MesenGbaConfig{}, rom);
        core->onActivate(kRate);
        core->reserveAudio(8192);
        Lanes lanes(2);
        // Presses are the one door a GBA core offers, so acceptance is theirs to hold: the twelve blocks stage twelve
        // each, and the helper's own warm-up pair (one press and its release) sits outside them.
        const auto pressesBefore = core->inputAccepted();
        const auto droppedBefore = core->inputDropped();
        checkWholeBlocksAreFree(*core, {lanes.ptrs[0], lanes.ptrs[1]}, GbaInput{});
        CHECK(core->inputAccepted() - pressesBefore == 2 + 12 * 12);
        CHECK(core->inputDropped() == droppedBefore);
    }
}

// The capture a fresh core's first block makes: captureStateSnapshot into the empty scratch it reuses (protected, so
// named through a derived class).
struct CaptureProbe : SystemBase {
    using SystemBase::SystemBase;
    static bool capture(SystemBase& core, std::vector<std::uint8_t>& dst) {
        return (core.*&CaptureProbe::captureStateSnapshot)(dst);
    }
};


TEST_CASE("a freshly built core's first block costs the boot savestate and nothing else",
          "[mesen][alloc]") {
    // A system added while others play is built and activated on the control thread, and a Mesen core's FIRST block
    // then runs on the block thread with its frame plumbing still cold: the control manager's port snapshot, the four
    // persistent RenderedFrame input copies (the PPU's, the decoder's two and the renderer's last) and the video
    // filter's output buffer (about 240 KiB for a NES). Those are warmed at activation now, so a core built directly
    // (as the cases above build theirs) has a first block that allocates and frees nothing, and a core the build
    // function makes (the one the engine runs) pays exactly one more thing: the boot savestate capture that
    // enableStateSnapshot arms for the first block. A Mesen console's capture allocates inside Mesen's serializer by
    // nature, and it cannot move off the block thread without moving emulation: NesApu::Serialize calls EndFrame, so
    // capturing at activation instead of at the first block's end would end an APU frame at a different point (and
    // parity catches it). The capture is pinned rather than moved: the first block's count is measured against one
    // capture on a twin core, so a regression that puts any other allocation back into that block fails here, on
    // every platform, without pinning a platform's allocator.
    const auto firstBlock = [](SystemBase& core, const std::vector<float*>& lanes) {
        return wholeBlock(core, 1024, lanes, true, NoInput{});
    };
    // What one boot capture costs, measured on a twin that has run the same first block: the capture's allocation
    // count follows its state's size, so a capture taken at boot (before the block) is not the same measurement.
    const auto captureAfterFirstBlock = [](SystemBase& twin, const std::vector<float*>& lanes) {
        wholeBlock(twin, 1024, lanes, false, NoInput{});
        std::vector<std::uint8_t> scratch;
        rp::test::beginCountingAllocations(true);
        const bool captured = CaptureProbe::capture(twin, scratch);
        const auto counted = rp::test::endCountingAllocations();
        REQUIRE(captured);
        REQUIRE(!scratch.empty());
        return counted;
    };
    std::string why;
    // The request's own build function, as the node that made it hands it over: what rp.host.systems/3 runs.
    const auto build = [&why](const SystemBuildRequest& request) {
        rp_error err{};
        auto core = request.build(1, request, kRate, &err);
        why = err.message;
        return core;
    };
    // The configs the requests point at, held here for their calls: a build reads the config's address and copies it,
    // so one whole test can share them.
    MesenNesConfig nesConfig;
    nesConfig.romPath = RP_BLIPTOASTER_ROM_PATH;
    MesenSmsConfig smsConfig, ggConfig, smsFmConfig;
    smsConfig.romPath = smsFmConfig.romPath = RP_SMS_ROM_PATH;
    ggConfig.romPath = RP_GG_ROM_PATH;
    ggConfig.gameGear = true;
    smsFmConfig.enableFm = true;
    MesenGbaConfig gbaConfig;
    const std::vector<std::uint8_t> nesRom = readFile(RP_BLIPTOASTER_ROM_PATH);
    const std::vector<std::uint8_t> smsRom = readFile(RP_SMS_ROM_PATH);
    const std::vector<std::uint8_t> ggRom = readFile(RP_GG_ROM_PATH);
    const auto nesRequest = [&] {
        SystemBuildRequest request;
        request.rom = nesRom;
        request.maxBlockFrames = 8192;
        request.build = rp::mesen::buildNesCore;
        request.config = &nesConfig;
        return request;
    };
    const auto smsRequest = [&](bool gameGear, bool enableFm) {
        SystemBuildRequest request;
        request.rom = gameGear ? ggRom : smsRom;
        request.maxBlockFrames = 8192;
        request.build = rp::mesen::buildSmsCore;
        request.config = gameGear ? &ggConfig : enableFm ? &smsFmConfig : &smsConfig;
        return request;
    };

    // A core built directly has no state snapshot enabled, so its first block is the frame plumbing's, which is warm.
    SECTION("NES, built directly") {
        auto core = nes(1, 0);
        core->reserveAudio(8192);
        Lanes lanes(2);
        const auto counted = firstBlock(*core, {lanes.ptrs[0], lanes.ptrs[1]});
        INFO("first block: " << counted.allocations << " allocations, " << counted.frees << " frees");
        CHECK(counted.allocations == 0);
        CHECK(counted.frees == 0);
    }
    SECTION("NES, built by the build function") {
        auto twin = build(nesRequest());
        REQUIRE(twin != nullptr);
        Lanes twinLanes(2);
        const auto capture = captureAfterFirstBlock(*twin, {twinLanes.ptrs[0], twinLanes.ptrs[1]});
        auto core = build(nesRequest());
        REQUIRE(core != nullptr);
        Lanes lanes(2);
        const auto counted = firstBlock(*core, {lanes.ptrs[0], lanes.ptrs[1]});
        INFO("first block: " << counted.allocations << " allocations, " << counted.frees << " frees; one capture: "
                             << capture.allocations << " allocations, " << capture.frees << " frees");
        REQUIRE(capture.allocations > 0);
        CHECK(counted.allocations == capture.allocations);
        CHECK(counted.frees == capture.frees);
    }
    SECTION("SMS, built directly") {
        auto core = sms(1);
        core->reserveAudio(8192);
        Lanes lanes(2);
        const auto counted = firstBlock(*core, {lanes.ptrs[0], lanes.ptrs[1]});
        INFO("first block: " << counted.allocations << " allocations, " << counted.frees << " frees");
        CHECK(counted.allocations == 0);
        CHECK(counted.frees == 0);
    }
    SECTION("SMS, built by the build function") {
        auto twin = build(smsRequest(false, false));
        REQUIRE(twin != nullptr);
        Lanes twinLanes(2);
        const auto capture = captureAfterFirstBlock(*twin, {twinLanes.ptrs[0], twinLanes.ptrs[1]});
        auto core = build(smsRequest(false, false));
        REQUIRE(core != nullptr);
        Lanes lanes(2);
        const auto counted = firstBlock(*core, {lanes.ptrs[0], lanes.ptrs[1]});
        INFO("first block: " << counted.allocations << " allocations, " << counted.frees << " frees; one capture: "
                             << capture.allocations << " allocations, " << capture.frees << " frees");
        REQUIRE(capture.allocations > 0);
        CHECK(counted.allocations == capture.allocations);
        CHECK(counted.frees == capture.frees);
    }
    // A settings change that rebuilds a Master System (gameGear, enableFm) builds the core the same way, so the
    // rebuilt core's first block is the same shape: the frame plumbing warm, one boot capture.
    SECTION("SMS rebuilt as a Game Gear, built directly") {
        auto core = std::make_unique<MesenSmsSystem>(1, ggConfig, readFile(RP_GG_ROM_PATH));
        core->onActivate(kRate);
        core->reserveAudio(8192);
        Lanes lanes(2);
        const auto counted = firstBlock(*core, {lanes.ptrs[0], lanes.ptrs[1]});
        INFO("first block: " << counted.allocations << " allocations, " << counted.frees << " frees");
        CHECK(counted.allocations == 0);
        CHECK(counted.frees == 0);
    }
    SECTION("SMS rebuilt as a Game Gear, built by the build function") {
        auto twin = build(smsRequest(true, false));
        REQUIRE(twin != nullptr);
        Lanes twinLanes(2);
        const auto capture = captureAfterFirstBlock(*twin, {twinLanes.ptrs[0], twinLanes.ptrs[1]});
        auto core = build(smsRequest(true, false));
        REQUIRE(core != nullptr);
        Lanes lanes(2);
        const auto counted = firstBlock(*core, {lanes.ptrs[0], lanes.ptrs[1]});
        INFO("first block: " << counted.allocations << " allocations, " << counted.frees << " frees; one capture: "
                             << capture.allocations << " allocations, " << capture.frees << " frees");
        REQUIRE(capture.allocations > 0);
        CHECK(counted.allocations == capture.allocations);
        CHECK(counted.frees == capture.frees);
    }
    SECTION("SMS rebuilt with FM on, built directly") {
        auto core = std::make_unique<MesenSmsSystem>(1, smsFmConfig, readFile(RP_SMS_ROM_PATH));
        core->onActivate(kRate);
        core->reserveAudio(8192);
        Lanes lanes(2);
        const auto counted = firstBlock(*core, {lanes.ptrs[0], lanes.ptrs[1]});
        INFO("first block: " << counted.allocations << " allocations, " << counted.frees << " frees");
        CHECK(counted.allocations == 0);
        CHECK(counted.frees == 0);
    }
    SECTION("SMS rebuilt with FM on, built by the build function") {
        auto twin = build(smsRequest(false, true));
        REQUIRE(twin != nullptr);
        Lanes twinLanes(2);
        const auto capture = captureAfterFirstBlock(*twin, {twinLanes.ptrs[0], twinLanes.ptrs[1]});
        auto core = build(smsRequest(false, true));
        REQUIRE(core != nullptr);
        Lanes lanes(2);
        const auto counted = firstBlock(*core, {lanes.ptrs[0], lanes.ptrs[1]});
        INFO("first block: " << counted.allocations << " allocations, " << counted.frees << " frees; one capture: "
                             << capture.allocations << " allocations, " << capture.frees << " frees");
        REQUIRE(capture.allocations > 0);
        CHECK(counted.allocations == capture.allocations);
        CHECK(counted.frees == capture.frees);
    }
    SECTION("GBA, built directly") {
        // A sibling fixture, so this SKIPs, counted, on a run without one (as CI's) rather than passing silently.
        const auto rom = resourceFixture("/roms/nanoloop287d.gba");
        if (rom.empty()) SKIP("the GBA fixture ROM is absent from the resources tree");
        auto core = std::make_unique<MesenGbaSystem>(1, MesenGbaConfig{}, rom);
        core->onActivate(kRate);
        core->reserveAudio(8192);
        Lanes lanes(2);
        const auto counted = firstBlock(*core, {lanes.ptrs[0], lanes.ptrs[1]});
        INFO("first block: " << counted.allocations << " allocations, " << counted.frees << " frees");
        CHECK(counted.allocations == 0);
        CHECK(counted.frees == 0);
    }
    SECTION("GBA, built by the build function") {
        const auto rom = resourceFixture("/roms/nanoloop287d.gba");
        if (rom.empty()) SKIP("the GBA fixture ROM is absent from the resources tree");
        SystemBuildRequest request;
        request.rom = rom;
        request.maxBlockFrames = 8192;
        request.build = rp::mesen::buildGbaCore;
        request.config = &gbaConfig;
        auto twin = build(request);
        REQUIRE(twin != nullptr);
        Lanes twinLanes(2);
        const auto capture = captureAfterFirstBlock(*twin, {twinLanes.ptrs[0], twinLanes.ptrs[1]});
        auto core = build(request);
        REQUIRE(core != nullptr);
        Lanes lanes(2);
        const auto counted = firstBlock(*core, {lanes.ptrs[0], lanes.ptrs[1]});
        INFO("first block: " << counted.allocations << " allocations, " << counted.frees << " frees; one capture: "
                             << capture.allocations << " allocations, " << capture.frees << " frees");
        REQUIRE(capture.allocations > 0);
        CHECK(counted.allocations == capture.allocations);
        CHECK(counted.frees == capture.frees);
    }
}

TEST_CASE("a re-activation grows a Mesen core's audio ring to the new block", "[mesen][alloc]") {
    // A plan's new maximum block reaches the core through reserveAudio, which is where the core's ring learns it (the
    // node's activate returns early for a core it holds and reserves for the new block).
    auto core = nes(1, 0);
    CHECK(core->audioRingCapacity() == 8192 + MesenAudioDevice::kMaxPlayBufferFrames);
    Lanes small(2);
    drainBlock(*core, 512, small.ptrs.data(), 2, false, true);  // sound in flight when the plan is re-activated
    core->reserveAudio(16384);
    CHECK(core->audioRingCapacity() == 16384 + MesenAudioDevice::kMaxPlayBufferFrames);
    Lanes big(2, 16384);
    drainBlock(*core, 16384, big.ptrs.data(), 2, false, true);
    CHECK(core->audioRingOverflow() == 0);
}

TEST_CASE("a Mesen core is sized to the plan it was built by, not the default", "[mesen][alloc]") {
    // The plan's maximum reaches the core in its build request, so activation sizes the ring and the per-block
    // scratches to it: a DAW that runs 64-frame blocks does not keep the memory an 8192-frame plan would need until a
    // host grows its block. A core built outside a plan (the direct cores the rest of this file builds) keeps the
    // console's default.
    SECTION("NES, at a 64-frame plan") {
        MesenNesConfig config;
        config.romPath = RP_BLIPTOASTER_ROM_PATH;
        const auto rom = readFile(RP_BLIPTOASTER_ROM_PATH);  // the request views it for the call
        SystemBuildRequest request;
        request.rom = rom;
        request.maxBlockFrames = 64;
        request.build = rp::mesen::buildNesCore;
        request.config = &config;
        rp_error err{};
        auto built = request.build(1, request, kRate, &err);
        REQUIRE(built != nullptr);
        auto* const core = dynamic_cast<MesenNesSystem*>(built.get());
        REQUIRE(core != nullptr);
        CHECK(core->audioRingCapacity() == 64 + MesenAudioDevice::kMaxPlayBufferFrames);
    }
    SECTION("a core built outside a plan keeps the default") {
        auto mesen = nes(1, 0);
        CHECK(mesen->audioRingCapacity() ==
              MesenAudioDevice::kDefaultBlockFrames + MesenAudioDevice::kMaxPlayBufferFrames);
    }
}

TEST_CASE("a boot's cost per console, through the build a system node makes", "[.][bench]") {
    using Clock = std::chrono::steady_clock;
    auto micros = [](Clock::time_point t0) {
        return std::chrono::duration<double, std::micro>(Clock::now() - t0).count();
    };
    constexpr int kRuns = 5;

    // A console's boot as its node makes one: the package's build function, and a config of its own type alive for the
    // call. The request views the boot's ROM, which the build copies into the core: what is timed is the console's
    // build, that copy included, as a node's build pays it.
    struct Boot {
        const char*                                                    name;
        std::vector<std::uint8_t>                                      rom;
        std::function<std::unique_ptr<SystemBase>(SystemBuildRequest)> build;
    };
    std::vector<Boot> boots;
    const auto nesBuild = [](SystemBuildRequest request) {
        MesenNesConfig cfg;
        request.build = rp::mesen::buildNesCore;
        request.config = &cfg;
        return request.build(1, request, kRate, nullptr);
    };
    const auto smsBuild = [](SystemBuildRequest request) {
        MesenSmsConfig cfg;
        request.build = rp::mesen::buildSmsCore;
        request.config = &cfg;
        return request.build(1, request, kRate, nullptr);
    };
    const auto gbaBuild = [](SystemBuildRequest request) {
        MesenGbaConfig cfg;
        request.build = rp::mesen::buildGbaCore;
        request.config = &cfg;
        return request.build(1, request, kRate, nullptr);
    };
    boots.push_back({"NES", readFile(RP_BLIPTOASTER_ROM_PATH), nesBuild});
    boots.push_back({"Master System", readFile(RP_SMS_ROM_PATH), smsBuild});
    if (auto gbaRom = resourceFixture("/roms/nanoloop287d.gba"); !gbaRom.empty())
        boots.push_back({"GBA", std::move(gbaRom), gbaBuild});

    std::printf("\nboot through the build at %.1f kHz: construct, onActivate (ROM, battery, savestate), the state "
                "snapshot; median of %d runs\n",
                kRate / 1000.0, kRuns);
    for (auto& boot : boots) {
        std::vector<double> built;
        for (int run = 0; run < kRuns; ++run) {
            SystemBuildRequest request;
            request.rom = boot.rom;
            const auto t0 = Clock::now();
            std::unique_ptr<SystemBase> core = boot.build(request);
            built.push_back(micros(t0));
            REQUIRE(core);
        }
        std::sort(built.begin(), built.end());
        std::printf("  %-16s boot %7.1f ms   (%zu KiB of ROM)\n", boot.name, built[built.size() / 2] / 1000.0,
                    boot.rom.size() / 1024);
    }
}
