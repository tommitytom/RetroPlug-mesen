#pragma once

// The ROMs and the directly built cores the Mesen cases share: the file reader, the synthetic GBA ROM, the GBA fixture
// the resources tree may hold, and one factory per console that powers a core on at the test rate.
//
// The synthetic GBA ROM is a copy of the generator in RetroPlug's GraphDocs.hpp (romFor, for "rp.mesen.gba"), moved
// here in part 3b-4. The factories are those of RetroPlug's SystemNode.test.cpp, moved with the cases that use them.
//
// Moved from RetroPlug's GraphDocs.hpp and SystemNode.test.cpp (part 3b-4).

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "system/SystemBase.hpp"
#include "system/mesen/MesenGbaConfig.hpp"
#include "system/mesen/MesenGbaSystem.hpp"
#include "system/mesen/MesenNesConfig.hpp"
#include "system/mesen/MesenNesSystem.hpp"
#include "system/mesen/MesenSmsConfig.hpp"
#include "system/mesen/MesenSmsSystem.hpp"
#include "transport/MidiTypes.hpp"

namespace mesentest {

inline constexpr double kRate = 48000.0;

inline std::vector<std::uint8_t> readFile(const char* path) {
    std::vector<std::uint8_t> bytes;
    if (std::FILE* f = std::fopen(path, "rb")) {
        std::fseek(f, 0, SEEK_END);
        bytes.resize(static_cast<std::size_t>(std::ftell(f)));
        std::fseek(f, 0, SEEK_SET);
        if (std::fread(bytes.data(), 1, bytes.size(), f) != bytes.size()) bytes.clear();
        std::fclose(f);
    }
    return bytes;
}

// A GBA node gates the bytes it is given, so the 1 KiB ROM (the smallest GbaConsole::LoadRom takes) carries the
// Nintendo logo the way every licensed cart does.
inline std::vector<std::uint8_t> syntheticGbaRom() {
    static constexpr std::uint8_t kGbaLogo[] = {
        0x24, 0xFF, 0xAE, 0x51, 0x69, 0x9A, 0xA2, 0x21, 0x3D, 0x84, 0x82, 0x0A, 0x84, 0xE4, 0x09, 0xAD,
        0x11, 0x24, 0x8B, 0x98, 0xC0, 0x81, 0x7F, 0x21, 0xA3, 0x52, 0xBE, 0x19, 0x93, 0x09, 0xCE, 0x20,
    };
    std::vector<std::uint8_t> rom(1024, 0);
    std::copy(std::begin(kGbaLogo), std::end(kGbaLogo), rom.begin() + 0x04);
    return rom;
}

// The bytes of a fixture the resources tree holds, or empty when it is not there (as CI runs): the GBA ROM is not in
// any public repository.
inline std::vector<std::uint8_t> resourceFixture(const char* relative) {
    const char* root = std::getenv("RETROPLUG_RESOURCES_DIR");
    if (!root) return {};
    return readFile((std::string(root) + relative).c_str());
}

inline std::unique_ptr<MesenNesSystem> nes(SystemId id, std::uint32_t exportMode) {
    MesenNesConfig cfg;
    cfg.romPath = RP_BLIPTOASTER_ROM_PATH;
    cfg.channelExportMode = exportMode;
    auto sys = std::make_unique<MesenNesSystem>(id, cfg, readFile(RP_BLIPTOASTER_ROM_PATH));
    sys->onActivate(kRate);
    return sys;
}

// The same core with BlipToaster's reliable link on. The in-repo image predates the capability byte the core reads at
// activate (its SIG says none), so this copy sets the bit: what the case measures is the host's side of the link (the
// frame window, the message buffer, the sync), which runs inside a block whether or not the ROM answers, not the ROM's
// receiver. Nothing else in the image moves.
inline std::unique_ptr<MesenNesSystem> linkedNes(SystemId id) {
    MesenNesConfig cfg;
    cfg.romPath = RP_BLIPTOASTER_ROM_PATH;
    auto rom = readFile(RP_BLIPTOASTER_ROM_PATH);
    REQUIRE(rom.size() > 0x10 + 19);
    rom[0x10 + 18] = 0x01;  // NesN8FifoRole::romAdvertisesLink: the SIG's capability byte, bit 0
    auto sys = std::make_unique<MesenNesSystem>(id, cfg, rom);
    sys->onActivate(kRate);
    return sys;
}

// smsggdj reads its options from the battery at boot: an empty SMDJ4 image with the v1 block (C, F, then PAL / SYNC /
// video / FM off, then their sum) at $3F60 of a 32 KB image, SYNC off so the song free-runs (smsSyncSong.ts).
inline std::vector<std::uint8_t> smsBattery() {
    std::vector<std::uint8_t> sram(32 * 1024, 0);
    const std::uint8_t header[] = {'S', 'M', 'D', 'J', '4', 1, 32}, options[] = {0x43, 0x46, 0, 0, 0, 0, 0};
    std::memcpy(sram.data(), header, sizeof header);
    std::memcpy(sram.data() + 0x3f60, options, sizeof options);
    return sram;
}

inline std::unique_ptr<MesenSmsSystem> sms(SystemId id) {
    MesenSmsConfig cfg;
    cfg.romPath = RP_SMS_ROM_PATH;
    cfg.enableFm = false;  // as the TS side builds it for smsggdj
    cfg.sram = smsBattery();
    auto sys = std::make_unique<MesenSmsSystem>(id, cfg, readFile(RP_SMS_ROM_PATH));
    sys->onActivate(kRate);
    return sys;
}

// A note-on for the NES (through its N8 FIFO), so the mix and every pin it plays carry signal.
inline void noteOn(SystemBase& sys, std::uint8_t channel, std::uint8_t key) {
    MidiEvent ev;
    ev.size = 3;
    ev.data[0] = static_cast<std::uint8_t>(0x90 | channel);
    ev.data[1] = key;
    ev.data[2] = 100;
    sys.onMidi(&ev, 1);
}

}  // namespace mesentest
