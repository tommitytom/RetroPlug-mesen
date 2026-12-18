// Triangle hold (NesConfig::RpTriangleHold, docs/handheld-perf-design.md section 3.4) against the stock triangle. While
// the triangle plays notes its period is 2 or more and the hold must change no sample. Parked at period 0 (where risa
// leaves it when stopped) the held level differs from the stepped sequence by one small step at the park, which must
// stay under -45 dBFS RMS over the second after it - and must differ, or the hold did not engage. Unparked, it is back
// in phase with the stepped sequence.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "NesTwin.hpp"
#include "system/DebugTarget.hpp"
#include "util/Determinism.hpp"

using namespace nestwin;

TEST_CASE("triangle hold changes no sample while the triangle plays notes, and bounds the residue of a park",
          "[nes][triangle-hold]") {
    REQUIRE(rp::deterministic());
    Twin t(readRom("bliptoaster.nes"), NesVideo::Exact, NesTriangle::Hold);

    // Boot, then the ROM's first MIDI message twice: it drops the first one it is sent.
    for (int b = 0; b < 150; ++b) {
        std::vector<::MidiEvent> events;
        if (b == 140 || b == 145) events.push_back(midi(0xB2, 7, 127));
        t.block(events);
        INFO("boot block " << b);
        expectSame(t);
    }

    // Notes on the triangle (MIDI channel 3) over four octaves, each held 8 blocks: identical sample for sample.
    double loudest = 0.0;
    bool stepping = false;
    for (int b = 0; b < 300; ++b) {
        std::vector<::MidiEvent> events;
        const auto note = static_cast<std::uint8_t>(36 + (b / 12) * 2);
        if (b % 12 == 0) events.push_back(midi(0x92, note, 100));
        if (b % 12 == 8) events.push_back(midi(0x82, note, 0));
        t.block(events);
        INFO("note block " << b);
        expectSame(t);
        double energy = 0.0;
        for (float s : t.a.left) energy += double(s) * double(s);
        loudest = std::max(loudest, energy / kFrames);
        const auto tri = t.b.sys->debugTarget()->getApuState().triangle;
        stepping = stepping || (tri.period >= 2 && tri.linearCounter > 0 && tri.lengthCounter > 0);
    }
    // Something sounded, and the triangle stepped at a note's period (2 or more, both counters running) on the core
    // that holds, so the comparison above compared the triangle playing notes, not another channel.
    CHECK(loudest > 1e-6);
    CHECK(stepping);

    // Park: period 0, the linear counter held at its reload (control flag set), a length loaded, the channel enabled:
    // the sequencer then steps every CPU cycle. Re-written before every block, in case the ROM's driver writes the
    // channel.
    const int parkBlocks = static_cast<int>(kRate) / static_cast<int>(kFrames);  // about one second
    double residue = 0.0;
    bool differs = false;
    for (int b = 0; b < parkBlocks; ++b) {
        t.both([](MesenNesSystem& s) {
            REQUIRE(s.writeCpuBus(0x4015, 0x0F));
            REQUIRE(s.writeCpuBus(0x4008, 0xFF));
            REQUIRE(s.writeCpuBus(0x400A, 0x00));
            REQUIRE(s.writeCpuBus(0x400B, 0x08));
        });
        t.block();
        for (std::uint32_t i = 0; i < kFrames; ++i) {
            const double d = double(t.a.left[i]) - double(t.b.left[i]);
            residue += d * d;
            differs = differs || d != 0.0;
        }
        if (b % 10 == 9) {
            INFO("park block " << b);
            REQUIRE(t.a.sys->debugTarget()->getApuState().triangle.period < 2);
        }
    }
    const double residueDb = 10.0 * std::log10(std::max(residue / (double(parkBlocks) * kFrames), 1e-30));
    std::printf("[triangle-hold] parked residue %.1f dBFS RMS over %d blocks\n", residueDb, parkBlocks);
    CHECK(differs);
    CHECK(residueDb < -45.0);

    // Unpark: a note's period again (128). The held sequencer kept stepping through the park, so it comes back in phase
    // with the stepped one: after a block both cores output the same step.
    t.both([](MesenNesSystem& s) {
        REQUIRE(s.writeCpuBus(0x400A, 0x80));
        REQUIRE(s.writeCpuBus(0x400B, 0x08));
    });
    t.block();
    const auto stepped = t.a.sys->debugTarget()->getApuState().triangle;
    const auto held = t.b.sys->debugTarget()->getApuState().triangle;
    REQUIRE(held.period >= 2);
    REQUIRE(held.linearCounter > 0);
    CHECK(held.outputVolume == stepped.outputVolume);
}
