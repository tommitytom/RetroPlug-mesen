// A held NES button against the live settings. The NES's control manager rebuilds its input devices, releasing every
// button, whenever the core's NesConfig differs from the copy it took at the last input scanline; the settings no input
// device reads are left out of that comparison (NesControlManager::UpdateControlDevices), so changing one live, an
// automated expansion volume among them, must leave a held button held.

#include <cstdint>
#include <string>

#include <catch2/catch_test_macros.hpp>

#include "MesenNodeRig.hpp"
#include "MesenTestRoms.hpp"
#include "graph/rp_node.h"
#include "system/mesen/InputTypes.hpp"
#include "system/mesen/MesenNesConfig.hpp"
#include "system/mesen/MesenNesSystem.hpp"
#include "testing/SystemTwin.hpp"

using namespace mesentest;
using rp::testing::Lanes;

TEST_CASE("a held NES button stays held through a live change to each setting no input device reads",
          "[nes][held-buttons]") {
    auto rig = mesenRig();
    REQUIRE(rig.set(knobbed("rp.mesen.nes", rig.boot("rp.mesen.nes", 1))).ok);
    auto* const core = dynamic_cast<MesenNesSystem*>(rig.builtCore(1));
    REQUIRE(core != nullptr);
    Lanes out(2);
    const rp_transport t{kRate, 120.0, 0.0, 0};
    // Six 512-frame blocks are about 64 ms: past the input scanline of three frames or more.
    const auto run = [&] {
        for (int b = 0; b < 6; ++b) rig.host->processBlock(512, t, out.ptrs.data(), 2);
    };
    run();
    constexpr auto kA = static_cast<std::uint8_t>(NesButton::A);
    core->pressButton(kA, true);
    run();
    REQUIRE(core->buttonDown(kA));
    run();
    REQUIRE(core->buttonDown(kA));  // held with nothing changed, so a release below is the edit's
    const auto stillHeld = [&] {
        run();
        CHECK(core->buttonDown(kA));
    };

    // Each edit moves its setting off the value the core was built with (the two cartridge-accuracy switches default to
    // the N8, 1), and the config read after it says it landed.
    SECTION("video") {
        REQUIRE(core->config().video == static_cast<std::uint32_t>(NesVideo::Exact));
        core->setVideo(static_cast<std::uint32_t>(NesVideo::Fast));
        stillHeld();
        CHECK(core->fastVideoActive());
    }
    SECTION("triangle") {
        REQUIRE(core->config().triangle == static_cast<std::uint32_t>(NesTriangle::Exact));
        core->setTriangle(static_cast<std::uint32_t>(NesTriangle::Hold));
        stillHeld();
        CHECK(core->triangleHoldActive());
    }
    SECTION("expansion volume, the node's param") {
        REQUIRE(core->config().expansionVolume != 40);
        REQUIRE(rig.host->setParam("sys", "expansionVolume", 40));
        stillHeld();
        CHECK(core->config().expansionVolume == 40);
    }
    SECTION("the 5B's noise") {
        REQUIRE(core->config().s5bNoise == 1);
        core->setS5bNoise(0);
        stillHeld();
        CHECK(core->config().s5bNoise == 0);
    }
    SECTION("the MMC5's phase reset") {
        REQUIRE(core->config().mmc5PhaseReset == 1);
        core->setMmc5PhaseReset(0);
        stillHeld();
        CHECK(core->config().mmc5PhaseReset == 0);
    }
    SECTION("the sprite limit") {
        REQUIRE_FALSE(core->config().removeSpriteLimit);
        core->setRemoveSpriteLimit(true);
        stillHeld();
        CHECK(core->config().removeSpriteLimit);
    }
}
