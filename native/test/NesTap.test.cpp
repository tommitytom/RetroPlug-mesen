// The NES's channel tap, the capability only a NES offers of the Mesen consoles, held on cores built directly and armed
// as the node arms one (`channelTap()->setExportMode(m)`, then `setBlockLanes` through the block drivers):
//
//   * a NES whose tap is armed over the mix keeps its mix ring to one block however long it runs (the narrow host's
//     path), and hears exactly what the mix alone hears;
//   * the tap is a capability a NES declares and the Master System and the GBA do not;
//   * a tap armed live on an activated NES sizes nothing on the block thread, and its audio path stays free.
//
// The GBA sections need a ROM no public repo carries and SKIP without it.
//
// Moved from RetroPlug's SystemNode.test.cpp (part 3b-4). Where RetroPlug's cases armed the tap through an Engine and
// its SyncTap trailer, the core's own tap is armed directly: the engine's half stays RetroPlug's.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "MesenBlockDrive.hpp"
#include "MesenTestRoms.hpp"
#include "graph/CountingAllocator.hpp"
#include "system/ChannelTap.hpp"
#include "system/SystemBase.hpp"
#include "system/mesen/MesenAudioDevice.hpp"
#include "system/mesen/MesenGbaSystem.hpp"
#include "system/mesen/MesenNesSystem.hpp"
#include "system/mesen/MesenSmsSystem.hpp"
#include "testing/SystemTwin.hpp"

using namespace mesentest;
using rp::testing::info;
using rp::testing::Lanes;

TEST_CASE("a NES whose tap is armed over the mix keeps its mix ring to one block, however long it runs",
          "[mesen][tap][alloc]") {
    // The narrow-host path: TS wires a single NES's mix on a host too narrow for its split, and the tap is armed
    // anyway. The step gates on ONE of the core's rings and the mix path drains the other, so the mix ring used to
    // keep each block's flush overshoot: at 512-frame blocks about 25 frames a block, which filled C4's fixed ring
    // after about 17 s and then dropped audio every block. The core gates on the ring the block drains
    // (SystemNode::prepare tells it the lane count, as the block drivers here do), so the mix ring keeps at most the
    // overshoot of one flush, as the plain mix path's does, and nothing is dropped.
    const auto oneFlush = [](MesenNesSystem& core) {
        // The most one gate's overshoot can be: the APU flush window (apuLatencyMs) in host frames.
        return static_cast<std::uint32_t>(std::ceil(core.config().apuLatencyMs / 1000.0 * kRate)) + 1;
    };
    // A NES on a 2-lane host with the tap armed anyway: what buildGraph sends for a split routing there, the mix wired.
    const auto narrowHost = [] {
        auto core = nes(1, 0);
        core->channelTap()->setExportMode(1);
        REQUIRE(core->channelExportMode() == 1);
        return core;
    };

    SECTION("past the capacity the drift filled, in one-frame blocks") {
        // A one-frame block needs one flush to satisfy the gate and drains one frame, so the old gate left a whole
        // flush in the mix ring every block: 40960 frames of ring in about 620 blocks, then a drop every block. 2000
        // blocks run well past that, and the fill stays within one block plus one flush the whole way.
        auto core = narrowHost();
        const std::uint32_t bound = 1 + oneFlush(*core);
        Lanes lanes(2);
        for (int b = 0; b < 2000; ++b) {
            drainBlock(*core, 1, lanes.ptrs.data(), 2, false, true);
            INFO("block " << b << ": fill " << core->audioRingFill() << " of " << core->audioRingCapacity());
            CHECK(core->audioRingFill() <= bound);
        }
        CHECK(core->audioRingOverflow() == 0);
        REQUIRE(core->channelExportMode() == 1);  // still armed: the case ran the defect's path, not a plain mix
        CHECK(core->tapOverflow() == 0);

        // And the drain of a real block, with emulated frames in it, allocates nothing (the snapshot interval is
        // charged first: 2000 one-frame blocks plus this stretch stay under it).
        chargeSnapshotInterval(*core);
        for (int b = 0; b < 16; ++b) {
            const auto counted = wholeBlock(*core, 512, {lanes.ptrs[0], lanes.ptrs[1]}, true, NoInput{});
            INFO("block " << b << ": " << counted.allocations << " allocations, " << counted.frees << " frees");
            REQUIRE(counted.allocations == 0);
            REQUIRE(counted.frees == 0);
            CHECK(core->audioRingFill() <= 512 + oneFlush(*core));
        }
        CHECK(core->audioRingOverflow() == 0);
    }

    SECTION("a driver that does not say which ring it drains keeps the tap's gate") {
        // SystemBase::setBlockLanes is how a driver says what its block drains; 0 (the default) is "not told", and a
        // core then keeps its own rule: the tap's rings whenever they are armed. The engine's node always tells, so
        // this is a test or tool's path, and it is held here rather than left as an accident: driven untold, the mix
        // ring keeps each block's flush overshoot (the tap ring is discarded and starts empty), so its fill grows past
        // one flush; told the two mix lanes, the same core drains the ring it gates on and stays bounded.
        Lanes untold(2), told(2);
        auto untoldCore = nes(1, 1);
        auto toldCore = nes(1, 1);
        untoldCore->reserveAudio(8192);
        toldCore->reserveAudio(8192);
        for (int b = 0; b < 8; ++b) {
            for (float* const lane : untold.ptrs) std::fill_n(lane, 512, 0.0f);
            untoldCore->prepareForBlock(info(512));
            while (untoldCore->stepIfBelowTarget(512)) {
            }
            untoldCore->finishBlock(info(512), untold.ptrs.data(), 2);
            drainBlock(*toldCore, 512, told.ptrs.data(), 2, false, true);
        }
        CHECK(untoldCore->availableFrames() == 0);  // the gate's metric is the tap's rings, which the mix drain emptied
        // Each block's flush overshoot stayed in the mix ring, so the fill is several flushes deep.
        CHECK(untoldCore->audioRingFill() > 1 + oneFlush(*untoldCore));
        CHECK(toldCore->audioRingFill() <= 1 + oneFlush(*toldCore));
    }

    SECTION("a short pins block does not set the mix discard's chunk") {
        // The mix path discards the tap's rings through chanAccum_[0], whose size a pins block assigns to ITS block
        // size. A one-frame pins block must not leave the discard draining a frame at a time, and a zero-frame one
        // must not leave a zero-size scratch at all: that loop would never advance. The engine never hands a block of
        // zero frames to finishBlock, so the zero-frame half drives the triad directly, as a tool could.
        auto core = nes(1, 1);
        core->reserveAudio(8192);
        Lanes pins(3), mix(2);
        std::vector<float*> tap;
        for (std::size_t k = 0; k < 3; ++k) {
            tap.push_back(pins.ptrs[k]);
            tap.push_back(pins.ptrs[k]);
        }
        drainBlock(*core, 1, tap.data(), tap.size(), false, true);      // a pins block of one frame
        auto counted = drainBlock(*core, 512, mix.ptrs.data(), 2, true, true);
        INFO("after a 1-frame pins block: " << counted.allocations << " allocations, " << counted.frees << " frees");
        CHECK(counted.allocations == 0);
        CHECK(counted.frees == 0);
        CHECK(core->tapDiscardChunk() == 8192);  // the reserved block, not the one-frame scratch the pins block left
        CHECK(core->audioRingOverflow() == 0);
        CHECK(core->tapOverflow() == 0);
        drainBlock(*core, 0, tap.data(), tap.size(), false, false);     // a pins block of none: the scratch empties
        counted = drainBlock(*core, 512, mix.ptrs.data(), 2, true, true);
        INFO("after a 0-frame pins block: " << counted.allocations << " allocations, " << counted.frees << " frees");
        CHECK(counted.allocations == 0);
        CHECK(counted.frees == 0);
        // The chunk is observed, not assumed: a zero one ends the discard with frames left (the guard in finishBlock)
        // and fails here, where relying on the loop's progress would have hung the suite instead.
        CHECK(core->tapDiscardChunk() == 8192);
        CHECK(core->audioRingOverflow() == 0);
        CHECK(core->tapOverflow() == 0);
    }

    SECTION("a narrow host hears exactly what the mix alone hears") {
        // What the fix buys the user: continuing audio at one block's latency. The mix path drains the mix ring and
        // gates on it, exactly as an unarmed NES does, so the tap changes nothing the host hears: no drift, no dropped
        // frames, no discontinuity at a block boundary. The comparison carries sound, which is what makes a drift
        // audible: BlipToaster ignores MIDI until 1.5 s have rendered, so both cores get the first note after that
        // boot, and notes keep coming for the rest of the run (a tracker note sustains until another replaces it).
        auto plain = nes(1, 0);
        auto tapped = narrowHost();
        // 400 blocks of 512 are 4.27 s: the ROM's boot, then over two seconds of the notes sounding, which is 200+
        // blocks of drift on the old gate (about 25 frames a block, so the mix ring's tail is heard a block late).
        Lanes mixed(2), stereo(2);
        constexpr std::uint8_t kKeys[] = {60, 64, 67, 72};
        std::uint64_t at = 0;
        bool heard = false;
        for (int b = 0; b < 400; ++b, at += 512) {
            for (const std::uint8_t key : kKeys)
                if (at >= static_cast<std::uint64_t>(1.5 * kRate) + std::uint64_t(key - kKeys[0]) * 12000 &&
                    at - 512 < static_cast<std::uint64_t>(1.5 * kRate) + std::uint64_t(key - kKeys[0]) * 12000) {
                    noteOn(*plain, 0, key);
                    noteOn(*tapped, 0, key);
                }
            drainBlock(*tapped, 512, mixed.ptrs.data(), 2, false, true);
            drainBlock(*plain, 512, stereo.ptrs.data(), 2, false, true);
            INFO("block " << b);
            CHECK(mixed.data[0] == stereo.data[0]);
            CHECK(mixed.data[1] == stereo.data[1]);
            for (float v : stereo.data[0]) heard = heard || v != 0.0f;
        }
        REQUIRE(heard);  // the comparison above held two silent lanes would hold nothing
        CHECK(tapped->audioRingOverflow() == 0);
        // The console ran the same frames too: the tap changes nothing the game sees either (the two rings fill in
        // lockstep, and the block that drains the mix gates on the mix).
        CHECK(ramHash(*tapped) == ramHash(*plain));
    }
}

TEST_CASE("the tap is a capability only a NES offers of the Mesen consoles", "[mesen][tap]") {
    // SystemBase::channelTap() is how a host finds the tap a split routing arms, so a core without one answers null and
    // nothing is armed. A console with a tap makes it the core itself, so the interface and the core's own mode
    // accessors are one mode; the Master System and the GBA have none.
    SECTION("NES") {
        auto core = nes(1, 0);
        REQUIRE(core->channelTap() != nullptr);
        CHECK(core->channelTap()->exportMode() == 0);
        // A core built at mode 0 and armed later sizes nothing: onActivate sized the tap's rings, its resample scratch
        // and each stream's blip, so an arm only switches the streams on. The blips are C blocks (CountingAllocator),
        // which only a glibc build counts; the rings and scratches are vectors and count in every build.
        rp::test::beginCountingAllocations(true);
        core->channelTap()->setExportMode(1);
        const auto arm = rp::test::endCountingAllocations();
        INFO("arm: " << arm.allocations << " allocations, " << arm.frees << " frees");
        CHECK(arm.allocations == 0);
        CHECK(arm.frees == 0);
        CHECK(core->channelExportMode() == 1);
    }
    SECTION("Master System") {
        auto core = sms(1);
        CHECK(core->channelTap() == nullptr);
    }
    SECTION("GBA") {
        auto core = std::make_unique<MesenGbaSystem>(1, MesenGbaConfig{}, syntheticGbaRom());
        core->onActivate(kRate);
        CHECK(core->channelTap() == nullptr);
    }
}

TEST_CASE("a tap armed live on an activated NES sizes nothing on the block thread, and its audio path stays free",
          "[mesen][tap][alloc]") {
    // A plugin routing change arms the tap through the plan's SyncTap trailer, which the block thread runs as it adopts
    // the new plan, i.e. BETWEEN two blocks, on the audio thread. Nothing may be SIZED or allocated there: the ring,
    // the per-block scratches, the tap's rings, its resample scratch and each stream's blip were all created at
    // activation (reserveAudio), so an arm only re-initialises the streams it switches on. The counted window is the
    // arm itself, C allocations included, because a stream's blip would be blip_new's malloc: what the counting
    // allocator's C half is for, and this case measures it. The operator-new half runs in every build. The C half is
    // only visible where countsCAllocations() is true (a plain glibc build): under ASan/TSan the sanitizer owns the
    // allocator and the C interposer is off by design, and Windows' static CRT and macOS have no glibc name to forward
    // to, so on those the zero below holds the C++ half and the C half is unmeasured rather than assumed. The blocks
    // after it are held the way the case above holds a core's: their drain is counted, their step is not. The arm is
    // the core's own tap, called as the trailer calls it; the engine's trailer is RetroPlug's to hold.
    auto core = nes(1, 0);
    REQUIRE(core->channelExportMode() == 0);
    CHECK(core->audioRingCapacity() == 8192 + MesenAudioDevice::kMaxPlayBufferFrames);

    Lanes plain(2, 8192);
    for (int b = 0; b < 4; ++b) {
        wholeBlock(*core, 4096, {plain.ptrs[0], plain.ptrs[1]}, false, NoInput{});  // real blocks: sound in flight
    }

    rp::test::beginCountingAllocations(true);  // the arm's blips are C blocks (see CountingAllocator)
    core->channelTap()->setExportMode(1);
    const auto arm = rp::test::endCountingAllocations();
    INFO("arm: " << arm.allocations << " allocations, " << arm.frees << " frees");
    CHECK(arm.allocations == 0);
    CHECK(arm.frees == 0);
    REQUIRE(core->channelExportMode() == 1);
    CHECK(core->channelLayout().size() == 3);

    // The blocks after it: the pins the arm just armed, drained through the node's six lanes.
    Lanes pins(3);
    std::vector<float*> tap;
    for (std::size_t k = 0; k < 3; ++k) {
        tap.push_back(pins.ptrs[k]);
        tap.push_back(pins.ptrs[k]);
    }
    chargeSnapshotInterval(*core);
    checkRaggedDrainsAreFree(*core, tap);
    CHECK(core->tapOverflow() == 0);

    // A long armed run, its drain counted a block at a time: the tap's rings take on more than a ringful (so their head
    // and tail wrap, and DrainChannel crosses the end mid-drain) and never drop or allocate.
    chargeSnapshotInterval(*core);
    for (int b = 0; b < 46; ++b) {
        const auto counted = drainBlock(*core, 512, tap.data(), tap.size(), true, true);
        INFO("block " << b << ": " << counted.allocations << " allocations, " << counted.frees << " frees");
        REQUIRE(counted.allocations == 0);
        REQUIRE(counted.frees == 0);
    }
    CHECK(core->tapOverflow() == 0);

    // And through the mix, which discards what the tap captured, a block at a time.
    Lanes mix(2);
    chargeSnapshotInterval(*core);
    checkRaggedDrainsAreFree(*core, {mix.ptrs[0], mix.ptrs[1]});
    CHECK(core->tapOverflow() == 0);
    CHECK(core->audioRingOverflow() == 0);
}
