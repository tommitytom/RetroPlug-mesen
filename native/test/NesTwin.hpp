#pragma once

// Two NES cores built from one ROM and driven in lockstep, the reference exact and the other with the speed knob under
// test: the same blocks, MIDI, presses and bus writes, so anything that differs between them is the knob. Shared by
// NesTriangleHold.test.cpp and NesFastVideo.test.cpp. Their binary powers every core on in one fixed state
// (retroplug-testing-deterministic, native/CMakeLists.txt), without which two cores built from one ROM start from
// different RAM.

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "system/DebugTarget.hpp"
#include "system/Sink.hpp"
#include "system/SystemTypes.hpp"
#include "system/mesen/MesenNesConfig.hpp"
#include "system/mesen/MesenNesSystem.hpp"
#include "transport/FrameBufferTriple.hpp"
#include "transport/MidiTypes.hpp"

#ifndef RP_ROMS_DIR
#error "RP_ROMS_DIR must be defined (the repo's test/roms)"
#endif

namespace nestwin {

inline constexpr double        kRate   = 48000.0;
// 10.7 ms: under one NES frame (16.6 ms NTSC), so a block publishes at most one picture.
inline constexpr std::uint32_t kFrames = 512;
inline constexpr std::uint32_t kWidth  = MesenNesSystem::kPixelWidth;
inline constexpr std::uint32_t kHeight = MesenNesSystem::kPixelHeight;

inline std::vector<std::uint8_t> readRom(const std::string& name) {
    const std::string path = std::string(RP_ROMS_DIR) + "/" + name;
    INFO(path);
    std::FILE* f = std::fopen(path.c_str(), "rb");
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

inline ::MidiEvent midi(std::uint8_t status, std::uint8_t d1, std::uint8_t d2) {
    ::MidiEvent e{};
    e.frame = 0;
    e.size = 3;
    e.data[0] = status;
    e.data[1] = d1;
    e.data[2] = d2;
    return e;
}

// The PPU snapshot of a core, through the SDK's sink (IDebugTarget::ppuStateInto).
inline rp::PpuState ppuOf(MesenNesSystem& s) {
    rp::PpuState p;
    s.debugTarget()->ppuStateInto(rp::assignTo(p));
    return p;
}

using Presses = std::vector<std::pair<std::uint8_t, bool>>;

struct Core {
    std::unique_ptr<MesenNesSystem> sys;
    std::vector<float>         left = std::vector<float>(kFrames);
    std::vector<float>         right = std::vector<float>(kFrames);
    std::vector<std::uint32_t> picture = std::vector<std::uint32_t>(kWidth * kHeight);
    bool                       published = false;

    // `state`: a savestate the core boots from (MesenNesConfig::savestate), as a project reload builds one.
    Core(const std::vector<std::uint8_t>& rom, NesVideo video, NesTriangle triangle,
         const std::vector<std::uint8_t>& state = {}) {
        MesenNesConfig cfg;
        cfg.n8Link = 1;  // raw MIDI: the reliable link's re-sends are not what these tests compare
        cfg.video = static_cast<std::uint32_t>(video);
        cfg.triangle = static_cast<std::uint32_t>(triangle);
        cfg.savestate = state;
        sys = std::make_unique<MesenNesSystem>(1, cfg, rom);
        sys->onActivate(kRate);
        REQUIRE(sys->activated());
    }

    // One block, as the engine's system node drives one, then the latest picture the core has published.
    void block(const std::vector<::MidiEvent>& events, const Presses& presses) {
        if (!events.empty()) sys->onMidi(events.data(), static_cast<std::uint32_t>(events.size()));
        for (const auto& [button, down] : presses) sys->pressButton(button, down);
        AudioBlockInfo info{};
        info.frames = kFrames;
        info.sampleRate = kRate;
        std::fill(left.begin(), left.end(), 0.0f);
        std::fill(right.begin(), right.end(), 0.0f);
        float* lanes[2] = {left.data(), right.data()};
        sys->setBlockLanes(2);
        sys->prepareForBlock(info);
        while (sys->stepIfBelowTarget(info.frames)) {
        }
        sys->finishBlock(info, lanes, 2);
        published = sys->framebuffer()->readInto(picture.data(), kWidth * kHeight);
    }
};

struct Twin {
    Core a;  // the reference: video and triangle exact
    Core b;  // the knobs under test
    // `state`: both cores boot from it (Core's `state`).
    Twin(const std::vector<std::uint8_t>& rom, NesVideo video, NesTriangle triangle,
         const std::vector<std::uint8_t>& state = {})
        : a(rom, NesVideo::Exact, NesTriangle::Exact, state), b(rom, video, triangle, state) {}
    void block(const std::vector<::MidiEvent>& events = {}, const Presses& presses = {}) {
        a.block(events, presses);
        b.block(events, presses);
    }
    // The same call on both cores, reference first.
    template <class F>
    void both(F&& f) {
        f(*a.sys);
        f(*b.sys);
    }
};

// The rows in which the two cores' latest pictures differ.
inline std::vector<std::uint32_t> differingRows(const Core& a, const Core& b) {
    std::vector<std::uint32_t> rows;
    for (std::uint32_t y = 0; y < kHeight; ++y) {
        if (std::memcmp(&a.picture[y * kWidth], &b.picture[y * kWidth], kWidth * sizeof(std::uint32_t)) != 0)
            rows.push_back(y);
    }
    return rows;
}

// The block's audio is one, bit for bit, and both cores show the same picture, but for row `allowedRow` (-1: none).
inline void expectSame(const Twin& t, int allowedRow = -1) {
    REQUIRE(std::memcmp(t.a.left.data(), t.b.left.data(), kFrames * sizeof(float)) == 0);
    REQUIRE(std::memcmp(t.a.right.data(), t.b.right.data(), kFrames * sizeof(float)) == 0);
    REQUIRE(t.a.published == t.b.published);
    if (!t.a.published) return;
    for (const std::uint32_t y : differingRows(t.a, t.b)) {
        INFO("row " << y);
        REQUIRE(static_cast<int>(y) == allowedRow);
    }
}

}  // namespace nestwin
