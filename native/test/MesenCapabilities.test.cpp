// The capability interfaces a Mesen core presents to the control plane's jobs (SystemCapabilities.hpp): memory() names
// the work RAM region and writes into it by range, sram() is present for the battery a core dumps, rom() holds the ROM
// image and the title field as the file stores it. RetroPlug's case held each capability, through the engine's jobs,
// to what the system-id RPCs return for the same system and to the ROM file; here each is held to the core's own
// accessors (getMemory, saveSramBytes) and to the ROM file the core was built from, on the NES and the Master System,
// and on a GBA (its fixture ROM is no public repo's, so that case SKIPs without RETROPLUG_RESOURCES_DIR).
//
// Moved from RetroPlug's Capabilities.test.cpp (part 3b-4).

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "MesenBlockDrive.hpp"
#include "MesenTestRoms.hpp"
#include "system/SystemBase.hpp"
#include "system/SystemCapabilities.hpp"
#include "system/mesen/MesenGbaSystem.hpp"
#include "system/mesen/MesenNesSystem.hpp"
#include "system/mesen/MesenSmsSystem.hpp"
#include "graph/rp_node.h"  // rp_transport, which testing/SystemTwin.hpp uses without naming
#include "testing/SystemTwin.hpp"

using namespace mesentest;
using rp::testing::Lanes;

namespace {

// Every capability of `core` against what its accessors answer, and against `rom`, the file it was built from. `title`
// is the ROM's title as the capability reads it: the header field up to its first byte that is not printable ASCII.
// The windows are a RAM write of `ramLength` bytes at `ramOffset` and header prefixes of each length in `headers`.
struct Windows {
    std::uint32_t              ramOffset = 16, ramLength = 32;
    std::vector<std::uint32_t> headers{16, 0x150};
};

void checkCapabilities(SystemBase& core, const std::vector<std::uint8_t>& rom, const std::string& title,
                       const Windows& w = {}) {
    Lanes lanes(2, 512);
    for (int b = 0; b < 8; ++b) drainBlock(core, 512, lanes.ptrs.data(), 2, false, true);

    // rp.system.memory/1: the work RAM, the one region the registry publishes every block.
    rp::MemoryCapability* const memory = core.memory();
    REQUIRE(memory != nullptr);
    REQUIRE(memory->regions().size() == 1);
    CHECK(std::string(memory->regions()[0].name) == "ram");
    CHECK(memory->regions()[0].type == rp::MemoryType::Ram);
    const auto ram = core.getMemory(rp::MemoryType::Ram, rp::AccessType::Read);
    REQUIRE(ram.valid());
    const std::size_t ramSize = ram.size();
    REQUIRE(ramSize >= w.ramOffset + w.ramLength);
    // A range write lands in the live core's RAM, and a range past the end is refused, writing nothing.
    std::vector<std::uint8_t> pattern(w.ramLength);
    for (std::size_t i = 0; i < pattern.size(); ++i) pattern[i] = static_cast<std::uint8_t>(0xA0 + i);
    CHECK(memory->write(0, w.ramOffset, pattern.data(), pattern.size()));
    const auto after = core.getMemory(rp::MemoryType::Ram, rp::AccessType::Read);
    REQUIRE(after.valid());
    CHECK(std::vector<std::uint8_t>(after.data() + w.ramOffset, after.data() + w.ramOffset + w.ramLength) == pattern);
    CHECK_FALSE(memory->write(0, static_cast<std::uint32_t>(ramSize - w.ramLength + 1), pattern.data(),
                              pattern.size()));
    CHECK_FALSE(memory->write(1, 0, pattern.data(), pattern.size()));

    // rp.system.sram/1: the dump is the core's battery memory whole, and a core with none dumps nothing, which the
    // engine refuses as "publishes no battery". The one live write is a compare-and-swap.
    rp::SramCapability* const sram = core.sram();
    REQUIRE(sram != nullptr);
    const auto battery = core.saveSramBytes();
    const auto cart = core.getMemory(rp::MemoryType::Sram, rp::AccessType::ReadWrite);
    if (cart.valid()) {
        CHECK(battery == std::vector<std::uint8_t>(cart.data(), cart.data() + cart.size()));
        const std::vector<std::uint8_t> before(cart.data(), cart.data() + 4), next{1, 2, 3, 4}, wrong{9, 9, 9, 9};
        CHECK(sram->write(0, next.data(), next.size(), wrong.data()) == rp::SramCapability::WriteResult::Changed);
        CHECK(sram->write(0, next.data(), next.size(), before.data()) == rp::SramCapability::WriteResult::Written);
        CHECK(std::vector<std::uint8_t>(cart.data(), cart.data() + 4) == next);
        CHECK(sram->write(static_cast<std::uint32_t>(cart.size()), next.data(), next.size(), nullptr) ==
              rp::SramCapability::WriteResult::OutOfRange);
    } else {
        CHECK(battery.empty());
    }

    // rp.system.rom/1: the ROM file, whole, and TS reads a header with readFilePrefix, a prefix of that file.
    rp::RomCapability* const romCap = core.rom();
    REQUIRE(romCap != nullptr);
    const auto image = romCap->image();
    CHECK(std::vector<std::uint8_t>(image.begin(), image.end()) == rom);
    for (const std::uint32_t length : w.headers) {
        INFO(length);
        REQUIRE(image.size() >= length);
        CHECK(std::vector<std::uint8_t>(image.begin(), image.begin() + length) ==
              std::vector<std::uint8_t>(rom.begin(), rom.begin() + length));
    }
    CHECK(std::string(romCap->title()) == title);
}

}  // namespace

TEST_CASE("each capability answers what the core and the ROM file answer, on the NES and the Master System",
          "[mesen][capability]") {
    SECTION("NES") {
        auto core = nes(1, 0);
        checkCapabilities(*core, readFile(RP_BLIPTOASTER_ROM_PATH), "");
    }
    SECTION("Master System") {
        MesenSmsConfig cfg;
        cfg.romPath = RP_SMS_ROM_PATH;
        auto core = std::make_unique<MesenSmsSystem>(1, cfg, readFile(RP_SMS_ROM_PATH));
        core->onActivate(kRate);
        checkCapabilities(*core, readFile(RP_SMS_ROM_PATH), "");
    }
}

TEST_CASE("each capability answers what the core and the ROM file answer, on a GBA", "[mesen][capability]") {
    const auto rom = resourceFixture("/roms/nanoloop287d.gba");
    if (rom.empty()) SKIP("the GBA fixture ROM is absent from the resources tree");
    auto core = std::make_unique<MesenGbaSystem>(1, MesenGbaConfig{}, rom);
    core->onActivate(kRate);
    std::string title;
    // The game title field, $A0-$AB, which this homebrew cart leaves blank (as the ROM stores it, so empty).
    for (std::size_t i = 0xA0; i < 0xAC && rom[i] >= 0x20 && rom[i] <= 0x7e; ++i)
        title.push_back(static_cast<char>(rom[i]));
    checkCapabilities(*core, rom, title);
}
