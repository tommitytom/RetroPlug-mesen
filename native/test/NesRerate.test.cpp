// A NES re-rated to 44.1 kHz renders what a NES built at 44.1 kHz renders. The startup order the audio design keeps:
// the engine is constructed and its cores are built at the DEFAULT rate, and the host's prepare re-rates them once the
// device has opened at whatever rate it obtained. That is only sound if a re-rated core is the core it would have been
// built as, so this holds the NES to it: the same ROM and the same note, one core built at 44.1 kHz and one built at
// 48 kHz and re-rated before its first block, and the two streams must be identical sample for sample.
//
// Moved from RetroPlug's EngineGraph.test.cpp (part 3b-4): the NES half of RetroPlug's case, driven through the core's
// block triad directly (the Game Boy and the engine's half stay RetroPlug's).

#include <algorithm>
#include <cstdint>
#include <memory>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "MesenTestRoms.hpp"
#include "system/SystemBase.hpp"
#include "system/mesen/MesenNesConfig.hpp"
#include "system/mesen/MesenNesSystem.hpp"
#include "graph/rp_node.h"  // rp_transport, which testing/SystemTwin.hpp uses without naming
#include "testing/SystemTwin.hpp"

using namespace mesentest;

TEST_CASE("a NES re-rated to 44.1 kHz renders what one built at 44.1 kHz renders", "[mesen][rerate]") {
    constexpr std::size_t kLane = 1024;  // one system's samples per block
    constexpr int         kBoot = 90;    // ~1 s: the NES fixture boots before it plays what it is sent
    constexpr int         kSend = kBoot + 10;
    constexpr int         kBlocks = 200;
    constexpr double      kTarget = 44100.0;
    auto renderAt = [&](bool fromDefault) {
        MesenNesConfig cfg;
        cfg.romPath = RP_BLIPTOASTER_ROM_PATH;
        auto nes = std::make_unique<MesenNesSystem>(1, cfg, readFile(RP_BLIPTOASTER_ROM_PATH));
        nes->onActivate(fromDefault ? kRate : kTarget);
        if (fromDefault) nes->onSampleRateChanged(kTarget);  // the host's prepare, after the device obtained 44100
        // The NES fixture (BOOT BLIPTOASTER) makes sound only for what it is SENT - it is a synth cart - so a run with
        // no note has silent lanes and would hold nothing. One Pulse1 note, sent at the same block in both runs, is
        // what makes "the NES is audible after a re-rate" a fact rather than a hope.
        MidiEvent note;
        note.frame = 0;
        note.size = 3;
        note.data[0] = 0x90;  // NoteOn, channel 1 -> Pulse1
        note.data[1] = 60;
        note.data[2] = 100;
        std::vector<float> left(kLane), right(kLane);
        float*             outs[2] = {left.data(), right.data()};
        std::vector<float> stream;
        for (int block = 0; block < kBlocks; ++block) {
            if (block == kSend) nes->onMidi(&note, 1);
            std::fill(left.begin(), left.end(), 0.0f);
            std::fill(right.begin(), right.end(), 0.0f);
            nes->setBlockLanes(2);
            nes->prepareForBlock(rp::testing::info(static_cast<std::uint32_t>(kLane), kTarget));
            while (nes->stepIfBelowTarget(static_cast<std::uint32_t>(kLane))) {
            }
            nes->finishBlock(rp::testing::info(static_cast<std::uint32_t>(kLane), kTarget), outs, 2);
            stream.insert(stream.end(), left.begin(), left.end());
            stream.insert(stream.end(), right.begin(), right.end());
        }
        return stream;
    };
    const std::vector<float> fresh = renderAt(false);
    const std::vector<float> rerated = renderAt(true);
    REQUIRE(fresh.size() == rerated.size());
    CHECK(fresh == rerated);
    // Not silence: a NES silent in BOTH runs compares equal, which is the vacuous case this case exists to rule out,
    // and a core that goes silent after a re-rate is exactly what a rate the core never took looks like.
    CHECK(std::any_of(fresh.begin(), fresh.end(), [](float v) { return v != 0.0f; }));
}
