#pragma once

// The block drivers the allocation cases share: one block as a node runs it (the lanes zeroed, the block's lane count
// told, prepare, step, finish), the ragged block sizes a host splits to, the host input each console's block carries,
// and the counted windows that hold a warmed core's block to allocating and freeing nothing, emulation included.
//
// The block thread's allocation promise: a warmed core's block allocates and frees nothing. Two kinds of case hold it.
// The audio path's own case drains a ring a previous block filled, so no emulated frame runs inside its window. The
// whole-block case runs the node's whole triad inside the window, so it also holds what a real block carries: Mesen's
// per-frame video path and the notification dispatch.
//
// Moved from RetroPlug's SystemNode.test.cpp (part 3b-4).

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "MesenTestRoms.hpp"
#include "graph/CountingAllocator.hpp"
#include "system/SystemBase.hpp"
#include "system/mesen/MesenGbaSystem.hpp"
#include "system/mesen/MesenNesSystem.hpp"
#include "system/mesen/MesenSmsSystem.hpp"
#include "graph/rp_node.h"  // rp_transport, which testing/SystemTwin.hpp uses without naming
#include "testing/SystemTwin.hpp"

namespace mesentest {

using rp::testing::info;
using rp::testing::Lanes;


// Host block sizes this file's other cases never run a core at, as parity/blocks-tiny.ts records the FL shapes: 1-frame
// blocks between odd sizes, a small block, and the plan's maximum, the widest swing a block's buffers have to survive.
constexpr std::array<std::uint32_t, 8> kRaggedBlocks = {33, 1, 222, 1, 7, 4096, 2, 8192};

// One block as the node runs it: zero the lanes the system sums into, prepare, and - when `fill` - run the step phase
// between the prepare and the drain. That order is the node's own triad, so the per-block counters the SMS and the NES
// reset in prepare are reset BEFORE the step and not after it. `frames` is a ragged size from kRaggedBlocks, or 512 for
// the long tapped run, so the scratches and the tap's rings see every shape. kRaggedBlocks drains ~12.5 k frames: well
// under SystemBase's 0.5 s snapshot interval (24 k frames at 48 kHz), so no savestate capture - which allocates, in
// Mesen's serializer - can land in a counted window. A counted stretch longer than that has to account for the publish
// (chargeSnapshotInterval below).
//
// The step stays OUTSIDE this window: the case holds the drain's own promise (the ring, the scratches, the tap), and
// the whole-block case below runs the step inside its window too.
inline rp::test::AllocationCount drainBlock(SystemBase& core, std::uint32_t frames, float* const* lanes,
                                            std::size_t laneCount, bool count, bool fill) {
    for (std::size_t l = 0; l < laneCount; ++l) std::fill_n(lanes[l], frames, 0.0f);
    core.setBlockLanes(laneCount);  // what a node's prepare tells a core: which ring this block drains
    core.prepareForBlock(info(frames));
    if (fill) {
        while (core.stepIfBelowTarget(frames)) {
        }
    }
    if (count) rp::test::beginCountingAllocations(true);
    core.finishBlock(info(frames), lanes, laneCount);
    return count ? rp::test::endCountingAllocations() : rp::test::AllocationCount{};
}

// Every ragged size on `core`, drained through `lanes`. The block drained at each size is the FIRST one at that size,
// filled by real emulation just before it (a window that found an empty ring would measure the zero-fill instead of
// the drain): a buffer that still grew lazily at a new high-water mark would allocate here. One 1-frame block is run
// first, so none of the counted drains is a core's first block: a first block's storage filling, and the boot capture
// a backend-built core arms, is the first-block case below; this one holds the drain on an already-running core.
inline void checkRaggedDrainsAreFree(SystemBase& core, const std::vector<float*>& lanes) {
    drainBlock(core, 1, lanes.data(), lanes.size(), false, true);
    for (const std::uint32_t frames : kRaggedBlocks) {
        const auto counted = drainBlock(core, frames, lanes.data(), lanes.size(), true, true);
        INFO(frames << " frames: " << counted.allocations << " allocations, " << counted.frees << " frees");
        REQUIRE(counted.allocations == 0);
        REQUIRE(counted.frees == 0);
    }
}

// The samples the step phase captured for the block in progress, before finishBlock drains them. Every backend stops
// stepping at the block's frame count, so "at least `frames`" is what proves the block was filled by emulation: a core
// whose step loop stopped, or a plan that refused the block, leaves the ring short, finishBlock blanks what is missing,
// and the window would have been vacuously free.
inline std::uint32_t capturedFrames(SystemBase& core) {
    if (auto* nes = dynamic_cast<MesenNesSystem*>(&core)) return nes->availableFrames();
    if (auto* sms = dynamic_cast<MesenSmsSystem*>(&core)) return sms->availableFrames();
    if (auto* gba = dynamic_cast<MesenGbaSystem*>(&core)) return gba->availableFrames();
    return 0;
}

// Host input a counted block carries: the calls a system node's applyInputs makes at the top of its prepare, before
// the core's prepareForBlock, at the frames the node's input queues tag each message with. A core's ingress queues are
// sized at activation from what a block's input can deliver, so staging a block's input grows nothing.
struct NoInput {
    void operator()(SystemBase&, std::uint32_t) const {}
};

// A NES's block of host input: MIDI at its frames (notes and clocks, which the N8 FIFO's role queues for the sample
// offset each message carries and, under BlipToaster's reliable link, frames as it releases them), a raw run on the
// node's `bytes` input, a message longer than a MidiEvent holds down that same raw door, and a burst of presses.
struct NesInput {
    void operator()(SystemBase& core, std::uint32_t frames) const {
        const auto note = [&core](std::uint32_t frame, std::uint8_t status, std::uint8_t key) {
            ::MidiEvent ev{};
            ev.frame = frame;
            ev.size  = 3;
            ev.data[0] = status;
            ev.data[1] = key;
            ev.data[2] = 100;
            core.onMidi(&ev, 1);
        };
        note(frames / 8, 0x90, 60);
        note(frames / 2, 0x80, 60);
        ::MidiEvent clock{};
        clock.frame   = frames / 4;
        clock.size    = 1;
        clock.data[0] = 0xF8;
        core.onMidi(&clock, 1);
        clock.frame = frames / 3;
        core.onMidi(&clock, 1);
        const std::uint8_t raw[] = {0x90, 67, 100, 0xF8, 0x80, 67, 0x00};
        core.pushCoreBytes(frames / 8, raw, sizeof raw, false);
        // A settings upload's shape: a SysEx far longer than a MidiEvent holds, down the raw door a node hands one to
        // (pushCoreBytes), which is also what a protocol node's bytes input reaches.
        std::array<std::uint8_t, 256> sysex{};
        sysex.front() = 0xF0;
        sysex.back()  = 0xF7;
        core.pushCoreBytes(frames / 3, sysex.data(), sysex.size(), false);
        for (int k = 0; k < 12; ++k)
            core.pressButton(static_cast<std::uint8_t>(k % 8), (k % 2) == 0);
    }
};

// A Master System's block of host input: the transport's level byte at its sample offset, and a burst of presses.
struct SmsInput {
    void operator()(SystemBase& core, std::uint32_t frames) const {
        const std::uint8_t levels[] = {0xFF, 0xF7, 0x7F, 0x77};
        core.pushCoreBytes(frames / 2, levels, sizeof levels, false);
        for (int k = 0; k < 12; ++k)
            core.pressButton(static_cast<std::uint8_t>(k % 8), (k % 2) == 0);
    }
};

// A GBA's block of host input: presses, the one door its core offers.
struct GbaInput {
    void operator()(SystemBase& core, std::uint32_t) const {
        for (int k = 0; k < 12; ++k)
            core.pressButton(static_cast<std::uint8_t>(k % 8), (k % 2) == 0);
    }
};

// One whole block as the node runs it, with the step phase inside the counted window: the block's host input, prepare,
// step until the core has filled the block, finish. This is the promise's real shape - a block with emulated frames,
// video frames, controller polls, host input and notifications in it - so it counts everything the block does, not just
// the drain, and the block it counts is proven filled above.
template <class Stage>
rp::test::AllocationCount wholeBlock(SystemBase& core, std::uint32_t frames, const std::vector<float*>& lanes,
                                     bool count, Stage stage) {
    for (float* const lane : lanes) std::fill_n(lane, frames, 0.0f);
    if (count) rp::test::beginCountingAllocations(true);
    stage(core, frames);
    core.setBlockLanes(lanes.size());  // what a node's prepare tells a core: which ring this block drains
    core.prepareForBlock(info(frames));
    while (core.stepIfBelowTarget(frames)) {
    }
    const std::uint32_t captured = count ? capturedFrames(core) : 0;  // read, not asserted, inside the window
    core.finishBlock(info(frames), lanes.data(), lanes.size());
    const auto counted = count ? rp::test::endCountingAllocations() : rp::test::AllocationCount{};
    // After the window: under -s or a reporter that records every assertion, a REQUIRE builds assertion stats, which
    // allocate, and every counted window would fail spuriously.
    if (count) REQUIRE(captured >= frames);
    return counted;
}

// A hash of a core's whole work RAM, to hold that a counted window really emulated: a plan that refused the block
// (Engine::processBlock's early return), a node that stopped stepping, or a core that stepped without running the
// console leaves the memory where it was. Read outside the counted window, on both sides of it.
inline std::uint64_t ramHash(SystemBase& core) {
    auto ram = core.getMemory(rp::MemoryType::Ram, rp::AccessType::Read);
    REQUIRE(ram.valid());
    std::uint64_t hash = 1469598103934665603ull;
    for (std::size_t i = 0; i < ram.size(); ++i) {
        hash ^= ram[i];
        hash *= 1099511628211ull;
    }
    return hash;
}

// Warm `core` through real blocks, then run every ragged size as a counted WHOLE block, the first block at each size
// being the counted one. The warm run is deliberately below the ragged set's maximum, so the 8192-frame window is still
// the first block at that size: a buffer that grew lazily at a new high-water mark would allocate there. ~4 k frames of
// warm-up is several emulated frames' worth of Mesen's frame path and of SameBoy's own per-frame work, so what remains
// is steady state, and it is long enough that a control manager which registers a port of its own has done so. A
// device's state capacity is its constructor's (`ClearState` keeps it), so no poll can be what sizes it.
template <class Stage>
void checkWholeBlocksAreFree(SystemBase& core, const std::vector<float*>& lanes, Stage stage) {
    core.pressButton(0, true);
    wholeBlock(core, 1024, lanes, false, stage);
    core.pressButton(0, false);
    for (int b = 0; b < 3; ++b) wholeBlock(core, 1024, lanes, false, stage);
    for (const std::uint32_t frames : kRaggedBlocks) {
        // A window holds what it staged landed, not only that it was free: nothing it delivered was refused. A
        // queue that grew instead of dropping would show in the allocation count above, and one sized 0 or an arena
        // bound off by one would show here.
        const std::uint64_t droppedBefore = core.inputDropped();
        const auto counted = wholeBlock(core, frames, lanes, true, stage);
        INFO(frames << " frames: " << counted.allocations << " allocations, " << counted.frees << " frees, "
                    << (core.inputDropped() - droppedBefore) << " dropped");
        REQUIRE(counted.allocations == 0);
        REQUIRE(counted.frees == 0);
        REQUIRE(core.inputDropped() == droppedBefore);
    }
}

// A core the Engine built publishes a whole savestate every 0.5 s of block frames (SystemBase's accumulator), and that
// capture allocates, in Mesen's streaming serializer. Charge a whole interval uncounted, through the publish call
// itself, so the capture happens HERE and not inside a counted window: every counted stretch below then stays under
// the interval (24 k frames at this file's rate) and cannot reach it.
inline void chargeSnapshotInterval(SystemBase& core) {
    core.publishStateSnapshot(static_cast<std::uint32_t>(kRate * 0.5), kRate);
}

}  // namespace mesentest
