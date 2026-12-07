// The Mesen consoles' ingress queues: what is past a queue's bound is dropped and counted while the core keeps running,
// a press burst coalesces so a release always lands, and a press of a byte the console has no button for drives no
// button. Each core is built directly and the counted block is run through the block drivers.
//
// The GBA sections need a ROM no public repo carries and SKIP without it.
//
// Moved from RetroPlug's SystemNode.test.cpp (part 3b-4); the Game Boy sections stay with SameBoy.

#include <cstdint>
#include <memory>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "MesenBlockDrive.hpp"
#include "MesenTestRoms.hpp"
#include "system/InputCapacity.hpp"
#include "system/SystemBase.hpp"
#include "system/mesen/MesenGbaSystem.hpp"
#include "system/mesen/MesenNesSystem.hpp"
#include "system/mesen/MesenSmsSystem.hpp"
#include "testing/SystemTwin.hpp"

using namespace mesentest;
using rp::testing::Lanes;

TEST_CASE("a core's ingress queues drop what is past their bound, count it, and keep running",
          "[mesen][input-drops]") {
    // Each queue is sized from what a block's doors can deliver (InputCapacity.hpp). A push past that bound is dropped
    // and counted rather than growing the queue on the block thread, and the core still runs the next block. The count
    // is the core's inputDropped(); inputAccepted() is the other half, holding that the pushes before the bound landed.
    const auto ran = [](SystemBase& core, const std::vector<float*>& lanes) {
        wholeBlock(core, 1024, lanes, true, NoInput{});  // the REQUIRE inside holds the block was really filled
    };

    // A Mesen core's press queue is the exception: it holds one transition a button (the block applies the whole queue
    // before the emulator polls its controller), so a burst coalesces instead of overrunning it, and it refuses
    // nothing. Its bound is the button range, which kPressInput covers (InputCapacity.hpp's static_assert).
    SECTION("NES presses") {
        auto core = nes(1, 0);
        core->reserveAudio(8192);
        Lanes lanes(2);
        for (std::uint32_t i = 0; i < rp::kPressInput + 3; ++i)
            core->pressButton(static_cast<std::uint8_t>(i % 8), (i % 2) == 0);
        CHECK(core->inputAccepted() == rp::kPressInput + 3);
        CHECK(core->inputDropped() == 0);
        ran(*core, {lanes.ptrs[0], lanes.ptrs[1]});
    }
    SECTION("SMS presses") {
        auto core = sms(1);
        core->reserveAudio(8192);
        Lanes lanes(2);
        for (std::uint32_t i = 0; i < rp::kPressInput + 2; ++i)
            core->pressButton(static_cast<std::uint8_t>(i % 8), (i % 2) == 0);
        CHECK(core->inputAccepted() == rp::kPressInput + 2);
        CHECK(core->inputDropped() == 0);
        ran(*core, {lanes.ptrs[0], lanes.ptrs[1]});
    }
    SECTION("GBA presses") {
        const auto rom = resourceFixture("/roms/nanoloop287d.gba");
        if (rom.empty()) SKIP("the GBA fixture ROM is absent from the resources tree");
        auto core = std::make_unique<MesenGbaSystem>(1, MesenGbaConfig{}, rom);
        core->onActivate(kRate);
        core->reserveAudio(8192);
        Lanes lanes(2);
        for (std::uint32_t i = 0; i < rp::kPressInput + 1; ++i)
            core->pressButton(static_cast<std::uint8_t>(i % 8), (i % 2) == 0);
        CHECK(core->inputAccepted() == rp::kPressInput + 1);
        CHECK(core->inputDropped() == 0);
        ran(*core, {lanes.ptrs[0], lanes.ptrs[1]});
    }
    SECTION("SMS levels") {
        // A level is a byte. The queue holds the midi door's longest run plus the bytes door's block, so one level
        // past that is dropped while the rest stay.
        auto core = sms(1);
        core->reserveAudio(8192);
        Lanes lanes(2);
        constexpr std::size_t kCapacity = std::size_t(rp::kMidiInput.bytes) + rp::kBytesInput.bytes;
        const std::vector<std::uint8_t> levels(kCapacity + 1, 0x5A);
        core->pushCoreBytes(0, levels.data(), levels.size(), false);
        CHECK(core->inputAccepted() == kCapacity);
        CHECK(core->inputDropped() == 1);
        ran(*core, {lanes.ptrs[0], lanes.ptrs[1]});
    }
    SECTION("NES N8 pending runs") {
        auto core = nes(1, 0);
        core->reserveAudio(8192);
        Lanes lanes(2);
        constexpr std::size_t kCapacity = std::size_t(rp::kMidiInput.messages) + rp::kBytesInput.messages;
        const std::uint8_t byte = 0xF8;
        for (std::size_t i = 0; i < kCapacity + 1; ++i) core->pushCoreBytes(0, &byte, 1, false);
        CHECK(core->inputAccepted() == kCapacity);
        CHECK(core->inputDropped() == 1);
        ran(*core, {lanes.ptrs[0], lanes.ptrs[1]});
    }
    SECTION("NES N8 pending bytes") {
        auto core = nes(1, 0);
        core->reserveAudio(8192);
        Lanes lanes(2);
        constexpr std::size_t kCapacity = std::size_t(rp::kMidiInput.bytes) + rp::kBytesInput.bytes;
        const std::vector<std::uint8_t> bytes(kCapacity + 2, 0xF8);
        core->pushCoreBytes(0, bytes.data(), bytes.size(), false);
        CHECK(core->inputDropped() == kCapacity + 2);   // a run past the arena is dropped whole, as a graph queue's is
        CHECK(core->inputAccepted() == 0);              // and none of it was taken, so the two halves agree
        ran(*core, {lanes.ptrs[0], lanes.ptrs[1]});
    }
}

TEST_CASE("a Mesen press burst cannot push a release out of its queue", "[mesen][input-drops]") {
    // In a quiescent session (the CLI, an offline render) every push applies inline on the control thread, so the
    // command ring bounds nothing between two renders: a host can queue more transitions than a block's doors deliver.
    // With a plain queue that dropped the tail, a burst of presses followed by a release could lose the release and
    // leave the button held. A Mesen core's queue holds one transition a button and is applied whole before the
    // emulator polls its controller, so a transition for a button already queued replaces its entry: the burst
    // collapses and the release always lands.
    const auto burst = [](auto& core) {
        for (std::uint32_t i = 0; i < rp::kPressInput + 64; ++i) core.pressButton(0, true);
        for (int i = 0; i < 4; ++i) core.pressButton(0, false);   // the releases, behind a queue a plain FIFO filled
        for (int i = 0; i < 4; ++i) core.pressButton(1, true);    // a button the burst never named still gets in
        CHECK(core.inputDropped() == 0);
        CHECK(core.inputAccepted() == rp::kPressInput + 72);
        // The counts alone cannot tell a coalescing that replaces a button's entry from one that keeps the first: both
        // refuse nothing and accept everything. What the fix buys is the surviving entry's value, so read it: button
        // 0's stands as a release (one that kept the press would leave that button held for the rest of the session),
        // the button the burst never named stands as its press, and a button nothing named holds nothing.
        bool down = true;
        REQUIRE(core.peekPendingPress(0, down));
        CHECK_FALSE(down);
        REQUIRE(core.peekPendingPress(1, down));
        CHECK(down);
        CHECK_FALSE(core.peekPendingPress(2, down));
    };
    // What the block does with the whole queue is the other half: it applies it, so the pad holds the two transitions
    // that stood, and empties it. Reading the queue alone would pass a block that cleared it without a SetBitValue.
    const auto padQuiet = [](auto& core) {
        CHECK_FALSE(core.buttonDown(0));
        CHECK_FALSE(core.buttonDown(1));
    };
    const auto applied = [](auto& core) {
        bool down = true;
        CHECK_FALSE(core.peekPendingPress(0, down));
        CHECK_FALSE(core.peekPendingPress(1, down));
        CHECK_FALSE(core.buttonDown(0));  // the release the burst ended on
        CHECK(core.buttonDown(1));        // the press the burst queued behind it
    };
    SECTION("NES") {
        auto core = nes(1, 0);
        core->reserveAudio(8192);
        Lanes lanes(2);
        burst(*core);
        padQuiet(*core);
        wholeBlock(*core, 1024, {lanes.ptrs[0], lanes.ptrs[1]}, true, NoInput{});  // applied, in a free block
        CHECK(core->inputDropped() == 0);
        applied(*core);
    }
    SECTION("SMS") {
        auto core = sms(1);
        core->reserveAudio(8192);
        Lanes lanes(2);
        burst(*core);
        padQuiet(*core);
        wholeBlock(*core, 1024, {lanes.ptrs[0], lanes.ptrs[1]}, true, NoInput{});
        CHECK(core->inputDropped() == 0);
        applied(*core);
    }
    SECTION("Game Boy Advance") {
        const auto rom = resourceFixture("/roms/nanoloop287d.gba");
        if (rom.empty()) SKIP("the GBA fixture ROM is absent from the resources tree");
        auto core = std::make_unique<MesenGbaSystem>(1, MesenGbaConfig{}, rom);
        core->onActivate(kRate);
        core->reserveAudio(8192);
        Lanes lanes(2);
        burst(*core);
        padQuiet(*core);
        wholeBlock(*core, 1024, {lanes.ptrs[0], lanes.ptrs[1]}, true, NoInput{});
        CHECK(core->inputDropped() == 0);
        applied(*core);
    }
}

TEST_CASE("a press of a byte the console has no button for drives no button",
          "[mesen][input-drops]") {
    // The press queue coalesces by the wire byte, so the entry that stands for a button is the last one naming it -
    // which is what the console ends up with only while no two entries drive one console bit. A byte outside a
    // console's button range therefore has to drive no bit rather than fall through onto one: a press of it queued
    // behind a release would else re-press the button that release released, the stuck button the coalescing exists to
    // prevent arriving by another road. The Master System already maps this way, its pad having no Select at all.
    const auto strayByte = [](auto& core, const std::uint8_t stray) {
        core.pressButton(4, true);      // A, the shared wire byte 4
        core.pressButton(stray, true);  // a byte outside this console's table
        core.pressButton(4, false);     // the release, which must be the last word on A
        CHECK(core.inputAccepted() == 3);  // the queue took all three: a byte it has no bit for is still a press
        CHECK(core.inputDropped() == 0);
        bool down = true;
        REQUIRE(core.peekPendingPress(4, down));
        CHECK_FALSE(down);
    };
    SECTION("NES") {
        auto core = nes(1, 0);
        strayByte(*core, 200);
    }
    SECTION("Master System") {
        auto core = sms(1);
        strayByte(*core, 200);
    }
    SECTION("Game Boy Advance") {
        const auto rom = resourceFixture("/roms/nanoloop287d.gba");
        if (rom.empty()) SKIP("the GBA fixture ROM is absent from the resources tree");
        auto core = std::make_unique<MesenGbaSystem>(1, MesenGbaConfig{}, rom);
        core->onActivate(kRate);
        strayByte(*core, 200);
    }
}
