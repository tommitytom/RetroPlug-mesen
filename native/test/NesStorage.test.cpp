// The NES's emulated SD card as a storage (RetroPlug's docs/n8-sd-card-dma-design.md section 4.2): the core reports
// the folder its N8 FIFO's card maps to, and the engine serves rp.system.storage/1 over it.
//
// Run via `build/bin/retroplug-mesen-test "[storage]"`.

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "system/SystemTypes.hpp"
#include "system/mesen/MesenNesConfig.hpp"
#include "system/mesen/MesenNesSystem.hpp"

namespace {

constexpr double kSampleRate = 48000.0;

std::vector<std::uint8_t> readRom() {
    std::FILE* f = std::fopen(RP_BLIPTOASTER_ROM_PATH, "rb");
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

}  // namespace

TEST_CASE("an NES reports its SD card's folder and label; a picked folder is the one reported", "[nes][storage]") {
    const std::filesystem::path picked = std::filesystem::temp_directory_path() / "rp-nes-storage-card";
    MesenNesConfig cfg;
    cfg.romPath = RP_BLIPTOASTER_ROM_PATH;
    cfg.sdRoot = picked.string();
    auto sys = std::make_unique<MesenNesSystem>(1, cfg, readRom());
    CHECK(sys->storageRoot().empty());  // not activated: no N8 FIFO role yet, so no storage
    sys->onActivate(kSampleRate);
    CHECK(sys->storageRoot() == picked.string());
    CHECK(std::string(sys->storageLabel()) == "SD Card");

    MesenNesConfig scratch;
    scratch.romPath = RP_BLIPTOASTER_ROM_PATH;
    auto other = std::make_unique<MesenNesSystem>(2, scratch, readRom());
    other->onActivate(kSampleRate);
    CHECK_FALSE(other->storageRoot().empty());  // the per-process scratch card
    CHECK(other->storageRoot() != picked.string());
}
