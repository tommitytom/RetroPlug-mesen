// Fast NES video (NesConfig::RpFastVideo, docs/handheld-perf-design.md section 3.3) held to the stock PPU: twin cores
// (NesTwin.hpp), one exact and one fast, play the same scripted session, and after every block their audio must be one
// bit for bit and their latest published pictures one pixel for pixel. Every in-repo BlipToaster build, so every
// cartridge family it ships on (FME-7, MMC5, N163, Sunsoft 5B, VRC6, VRC7). Lite frames are not published, so the
// picture compared is the last one each core drew - which fast video holds equal to the stock one by construction.
// risa, the case that proves MMC5's scanline IRQ stays on its dot under lite frames, is the risa
// repo's full run: BlipToaster never enables that IRQ.

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "NesTwin.hpp"
#include "system/DebugTarget.hpp"
#include "system/MemoryAccessor.hpp"
#include "system/MemoryType.hpp"
#include "system/mesen/NesEverdriveFifo.hpp"
#include "system/mesen/InputTypes.hpp"
#include "util/Determinism.hpp"

using namespace nestwin;

namespace {

std::vector<const char*> kVariants = {"bliptoaster.nes",      "bliptoaster-mmc5.nes", "bliptoaster-n163.nes",
                                      "bliptoaster-s5b.nes",  "bliptoaster-vrc6.nes", "bliptoaster-vrc7.nes"};

// The session every build plays, by block (kFrames, 10.7 ms each): the boot, the first MIDI message twice (the ROM
// drops its first one), a note every 20 blocks on the 2A03's five channels and the cartridge's first (MIDI channel 6),
// a silent stretch, button taps that move the monitor's cursor and pages, a three-note chord, and a silent tail. The
// silent stretches are where the picture holds still, so they are where fast video plans lite frames.
constexpr int kSessionBlocks = 760;
constexpr std::uint8_t kChannels[] = {0, 1, 2, 3, 5};  // MIDI channels 1-4 and 6, zero-based

struct Step {
    std::vector<::MidiEvent> midi;
    Presses                  presses;
};

Step sessionStep(int b) {
    Step s;
    if (b == 140 || b == 145) s.midi.push_back(midi(0xB0, 7, 127));
    if (b >= 150 && b < 450) {
        const int k = (b - 150) / 20, phase = (b - 150) % 20;
        const std::uint8_t ch = kChannels[k % 5];
        const auto note = static_cast<std::uint8_t>(48 + (k * 7) % 24);
        if (phase == 0) s.midi.push_back(midi(static_cast<std::uint8_t>(0x90 | ch), note, 100));
        if (phase == 12) s.midi.push_back(midi(static_cast<std::uint8_t>(0x80 | ch), note, 0));
    }
    static constexpr std::pair<int, NesButton> kTaps[] = {
        {520, NesButton::Down},  {540, NesButton::Down}, {560, NesButton::Right}, {580, NesButton::Select},
        {600, NesButton::Start}, {620, NesButton::Up},   {640, NesButton::A},     {660, NesButton::Left}};
    for (const auto& [at, button] : kTaps) {
        if (b == at) s.presses.push_back({static_cast<std::uint8_t>(button), true});
        if (b == at + 4) s.presses.push_back({static_cast<std::uint8_t>(button), false});
    }
    for (std::uint8_t ch : {std::uint8_t{0}, std::uint8_t{1}, std::uint8_t{2}}) {
        const auto note = static_cast<std::uint8_t>(60 + 4 * ch);
        if (b == 680) s.midi.push_back(midi(static_cast<std::uint8_t>(0x90 | ch), note, 110));
        if (b == 720) s.midi.push_back(midi(static_cast<std::uint8_t>(0x80 | ch), note, 0));
    }
    return s;
}

// The screenshot a savestate opens with (Mesen's SaveStateManager: "MSS", three version / type words, then the video
// data, whose sixth word is the compressed size): the PPU's output buffer as the core holds it at that moment, which is
// what the UI's state snapshot (and a Zapper's light sense) reads. Compressed, so equal bytes mean an equal buffer.
std::vector<std::uint8_t> screenshotOf(const Core& c) {
    const std::vector<std::uint8_t> state = c.sys->saveStateBytes();
    REQUIRE(state.size() >= 35);
    const std::size_t size = static_cast<std::size_t>(state[31]) | static_cast<std::size_t>(state[32]) << 8 |
                             static_cast<std::size_t>(state[33]) << 16 | static_cast<std::size_t>(state[34]) << 24;
    REQUIRE(state.size() >= 35 + size);
    return std::vector<std::uint8_t>(state.begin(), state.begin() + static_cast<std::ptrdiff_t>(35 + size));
}

int scanlineOf(Core& c) { return ppuOf(*c.sys).scanline; }

// Frames the PPU has planned since power-on, from its frame counter: power-on starts at line 0 of frame 1 (no plan),
// each pre-render line plans one, and the counter steps at line 240.
std::uint32_t framesPlanned(Core& c) {
    const rp::PpuState p = ppuOf(*c.sys);
    return p.frameCount - (p.scanline >= 240 ? 2u : 1u);
}

// Plays the session on `t` until the fast core is in the middle of a lite frame's visible lines, from block `from` on;
// returns the next block to play, or -1 if it never got there.
int runToMidLiteFrame(Twin& t, int from) {
    for (int b = 0; b < kSessionBlocks; ++b) {
        const Step s = sessionStep(b);
        t.block(s.midi, s.presses);
        INFO("block " << b);
        expectSame(t);
        if (b < from || t.b.sys->videoFrameKind() != 0) continue;
        const int line = scanlineOf(t.b);
        if (line >= 16 && line < 224) return b + 1;
    }
    return -1;
}

}  // namespace

TEST_CASE("fast video publishes every picture the stock PPU does, and changes no sample, on every BlipToaster build",
          "[nes][fast-video]") {
    REQUIRE(rp::deterministic());
    for (const char* rom : kVariants) {
        INFO(rom);
        Twin t(readRom(rom), NesVideo::Fast, NesTriangle::Exact);
        REQUIRE(t.b.sys->fastVideoActive());
        int pictures = 0, screenshots = 0;
        std::vector<std::uint32_t> shown;
        for (int b = 0; b < kSessionBlocks; ++b) {
            const Step s = sessionStep(b);
            t.block(s.midi, s.presses);
            INFO("block " << b);
            expectSame(t);
            // In vblank the stock PPU's buffer holds the whole frame it just drew; a lite frame's must hold the same.
            if (scanlineOf(t.a) >= 240 && t.b.sys->videoFrameKind() == 0) {
                const bool sameScreenshot = screenshotOf(t.a) == screenshotOf(t.b);
                REQUIRE(sameScreenshot);
                ++screenshots;
            }
            if (t.a.published && t.a.picture != shown) {
                ++pictures;
                shown = t.a.picture;
            }
        }
        const auto fast = t.b.sys->videoFrameCounts();
        const auto exact = t.a.sys->videoFrameCounts();
        std::printf("[fast-video] %s: lite %u full %u partial %u converted %u, %d distinct pictures, "
                    "%d lite screenshots\n",
                    rom, fast[0], fast[1], fast[2], fast[3], pictures, screenshots);
        CHECK(pictures >= 5);  // the session redrew the screen: the frames compared were not all one picture
        CHECK(fast[0] > 0);    // and fast video skipped frames while it held still
        CHECK(fast[2] > 0);    // and drew the notes' monitor updates as partial frames, not whole ones
        CHECK(screenshots > 0);
        CHECK(exact[0] == 0);
        CHECK(exact[2] == 0);
        CHECK(exact[3] == 0);
        // Every planned frame is counted once: a converted lite frame moves from `lite` to `converted`.
        const std::uint32_t planned = framesPlanned(t.a);
        CHECK(exact[1] == planned);
        CHECK(fast[0] + fast[1] + fast[2] + fast[3] == planned);
        // VRC7's session changes the picture mid-frame, so a lite frame is converted: RpMidFrame's seeding ran.
        if (std::string(rom) == "bliptoaster-vrc7.nes") CHECK(fast[3] > 0);
    }
}

TEST_CASE("switching video live, exact to fast and back, keeps every picture", "[nes][fast-video]") {
    REQUIRE(rp::deterministic());
    Twin t(readRom("bliptoaster.nes"), NesVideo::Exact, NesTriangle::Exact);
    for (int b = 0; b < kSessionBlocks; ++b) {
        if (b == 200) t.b.sys->setVideo(static_cast<std::uint32_t>(NesVideo::Fast));
        if (b == 470) t.b.sys->setVideo(static_cast<std::uint32_t>(NesVideo::Exact));
        if (b == 600) t.b.sys->setVideo(static_cast<std::uint32_t>(NesVideo::Fast));
        const Step s = sessionStep(b);
        t.block(s.midi, s.presses);
        INFO("block " << b);
        expectSame(t);
    }
    CHECK(t.b.sys->videoFrameCounts()[0] > 0);
}

TEST_CASE("a soft reset in the middle of a lite frame keeps every picture", "[nes][fast-video]") {
    REQUIRE(rp::deterministic());
    Twin t(readRom("bliptoaster.nes"), NesVideo::Fast, NesTriangle::Exact);
    const int next = runToMidLiteFrame(t, 460);  // the silent stretch after the notes
    REQUIRE(next > 0);
    INFO("reset after block " << next - 1 << ", line " << scanlineOf(t.b));
    // Auto -> NTSC keeps the timing; MesenNesSystem::setRegion resets the console (Emulator::Reset, a soft reset).
    t.both([](MesenNesSystem& s) { s.setRegion(1); });
    for (int b = next; b < kSessionBlocks; ++b) {
        const Step s = sessionStep(b);
        t.block(s.midi, s.presses);
        INFO("block " << b);
        expectSame(t);
    }
    CHECK(t.b.sys->videoFrameCounts()[0] > 0);
}

TEST_CASE("a soft reset in the vblank of a lite frame keeps every picture", "[nes][fast-video]") {
    // The lite frame was already sent: its buffer is the published picture, the one the stock PPU's frame also left
    // current, and the frame the reset starts (at line 0, with no buffer swap) draws into it on both.
    REQUIRE(rp::deterministic());
    Twin t(readRom("bliptoaster.nes"), NesVideo::Fast, NesTriangle::Exact);
    const int next = runToMidLiteFrame(t, 460);
    REQUIRE(next > 0);
    while (scanlineOf(t.b) < 241) t.both([](MesenNesSystem& s) { s.stepInstruction(); });
    REQUIRE(scanlineOf(t.a) == scanlineOf(t.b));
    REQUIRE(t.b.sys->videoFrameKind() == 0);
    INFO("reset after block " << next - 1 << ", line " << scanlineOf(t.b));
    t.both([](MesenNesSystem& s) { s.setRegion(1); });
    const bool sameScreenshot = screenshotOf(t.a) == screenshotOf(t.b);
    REQUIRE(sameScreenshot);
    for (int b = next; b < kSessionBlocks; ++b) {
        const Step s = sessionStep(b);
        t.block(s.midi, s.presses);
        INFO("block " << b);
        expectSame(t);
    }
    CHECK(t.b.sys->videoFrameCounts()[0] > 0);
}

TEST_CASE("a savestate taken in the middle of a lite frame boots to the stock pictures", "[nes][fast-video]") {
    REQUIRE(rp::deterministic());
    const std::vector<std::uint8_t> rom = readRom("bliptoaster.nes");
    Twin t(rom, NesVideo::Fast, NesTriangle::Exact);
    const int next = runToMidLiteFrame(t, 460);
    REQUIRE(next > 0);
    INFO("state after block " << next - 1 << ", line " << scanlineOf(t.b));
    // A project reload builds a fresh core from the state the UI last captured. Two from the fast core's (one exact,
    // one fast) must agree from the first block, and match a core booted from the exact twin's state from the second
    // picture on: the frame in progress was saved off lite lines, which hold no sprite evaluation and no pattern
    // fetches, so the stock PPU itself draws the rest of that one frame from what they left.
    Twin u(rom, NesVideo::Fast, NesTriangle::Exact, t.b.sys->saveStateBytes());
    Core reference(rom, NesVideo::Exact, NesTriangle::Exact, t.a.sys->saveStateBytes());
    int pictures = 0;
    for (int b = next; b < kSessionBlocks; ++b) {
        const Step s = sessionStep(b);
        u.block(s.midi, s.presses);
        reference.block(s.midi, s.presses);
        INFO("block " << b);
        expectSame(u);
        REQUIRE(std::memcmp(reference.left.data(), u.b.left.data(), kFrames * sizeof(float)) == 0);
        REQUIRE(std::memcmp(reference.right.data(), u.b.right.data(), kFrames * sizeof(float)) == 0);
        REQUIRE(reference.published == u.b.published);
        if (!reference.published) continue;
        if (++pictures >= 2) REQUIRE(reference.picture == u.b.picture);
    }
    CHECK(u.b.sys->videoFrameCounts()[0] > 0);
}

TEST_CASE("an OAMADDR write after dot 257 of a lite rendering line is zeroed as the stock PPU zeroes it",
          "[nes][fast-video]") {
    REQUIRE(rp::deterministic());
    Twin t(readRom("bliptoaster.nes"), NesVideo::Fast, NesTriangle::Exact);
    const int next = runToMidLiteFrame(t, 460);
    REQUIRE(next > 0);
    // Step both cores, an instruction at a time, into the sprite-fetch dots (257-320) of a visible line the fast core
    // runs event-only, where the stock PPU zeroes OAMADDR on every dot and the lite line only at 257.
    bool landed = false;
    for (int i = 0; i < 20000 && !landed; ++i) {
        t.both([](MesenNesSystem& s) { s.stepInstruction(); });
        const rp::PpuState p = ppuOf(*t.b.sys);
        landed = t.b.sys->videoFrameKind() == 0 && p.scanline >= 0 && p.scanline < 240 && p.cycle >= 258 &&
                 p.cycle <= 300 && (p.mask & 0x18) != 0;
    }
    REQUIRE(landed);
    INFO("line " << scanlineOf(t.b) << ", dot " << ppuOf(*t.b.sys).cycle);
    t.both([](MesenNesSystem& s) { REQUIRE(s.writeCpuBus(0x2003, 0x40)); });
    t.both([](MesenNesSystem& s) { s.stepInstruction(); });
    const rp::PpuState a = ppuOf(*t.a.sys);
    const rp::PpuState b = ppuOf(*t.b.sys);
    REQUIRE(a.scanline == b.scanline);
    REQUIRE(a.cycle == b.cycle);
    CHECK(a.spriteRamAddr == 0);  // the stock PPU zeroed it on the next dot
    CHECK(b.spriteRamAddr == a.spriteRamAddr);
    for (int blk = next; blk < kSessionBlocks; ++blk) {
        const Step s = sessionStep(blk);
        t.block(s.midi, s.presses);
        INFO("block " << blk);
        expectSame(t);
    }
}

TEST_CASE("sprites moved in vblank are drawn as partial frames that match the stock PPU", "[nes][fast-video]") {
    // BlipToaster draws no sprites ($2001 = $0A), so its own session never changes OAM: here both cores get the same
    // sprites, turned on and moved through the CPU bus in vblank, in the silent stretch where the ROM writes neither
    // $2001 nor OAM. A frame whose only change is a moved sprite plans as partial and draws the lines it covered and
    // covers, over the last picture.
    REQUIRE(rp::deterministic());
    Twin t(readRom("bliptoaster.nes"), NesVideo::Fast, NesTriangle::Exact);
    constexpr int kFrom = 460, kTo = 516;  // the silent stretch, before the first button tap (520)
    for (int b = 0; b < kFrom; ++b) {
        const Step s = sessionStep(b);
        t.block(s.midi, s.presses);
        INFO("block " << b);
        expectSame(t);
    }
    // Both cores, an instruction at a time, into the vblank lines, where an OAM write changes nothing a frame in
    // progress shows; then the writes, OAMADDR back at 0 as the frames before left it (it is in a frame's signature).
    const auto inVblank = [&](const std::vector<std::pair<std::uint16_t, std::uint8_t>>& writes) {
        bool landed = false;
        for (int i = 0; i < 40000 && !landed; ++i) {
            const int line = scanlineOf(t.b);
            landed = line >= 241 && line < 255;
            if (!landed) t.both([](MesenNesSystem& s) { s.stepInstruction(); });
        }
        REQUIRE(landed);
        REQUIRE(scanlineOf(t.a) == scanlineOf(t.b));
        for (const auto& w : writes) t.both([&](MesenNesSystem& s) { REQUIRE(s.writeCpuBus(w.first, w.second)); });
        t.both([](MesenNesSystem& s) { REQUIRE(s.writeCpuBus(0x2003, 0)); });
    };
    std::uint8_t ys[8], xs[8];
    std::vector<std::pair<std::uint16_t, std::uint8_t>> setup = {{0x2001, 0x1E}, {0x2003, 0}};
    for (std::uint8_t i = 0; i < 8; ++i) {
        ys[i] = static_cast<std::uint8_t>(30 + i * 22);
        xs[i] = static_cast<std::uint8_t>(20 + i * 26);
        for (std::uint8_t v : {ys[i], static_cast<std::uint8_t>(0x41 + i), static_cast<std::uint8_t>(i & 3), xs[i]})
            setup.push_back({0x2004, v});
    }
    inVblank(setup);
    const std::uint32_t partialBefore = t.b.sys->videoFrameCounts()[2];
    int pictures = 0;
    std::vector<std::uint32_t> shown;
    for (int b = kFrom; b < kTo; ++b) {
        if (b > kFrom && (b - kFrom) % 3 == 0) {
            // One sprite a step: down (wrapping past the bottom, so it also leaves lines and comes back at the top) and
            // right; every fourth step parks it below the screen.
            const auto i = static_cast<std::uint8_t>(((b - kFrom) / 3) % 8);
            ys[i] = (b - kFrom) % 12 == 0 ? std::uint8_t{0xF0} : static_cast<std::uint8_t>((ys[i] + 37) % 232);
            xs[i] = static_cast<std::uint8_t>(xs[i] + 11);
            inVblank({{0x2003, static_cast<std::uint8_t>(i * 4)},
                      {0x2004, ys[i]},
                      {0x2003, static_cast<std::uint8_t>(i * 4 + 3)},
                      {0x2004, xs[i]}});
        }
        const Step s = sessionStep(b);
        t.block(s.midi, s.presses);
        INFO("block " << b);
        expectSame(t);
        if (t.a.published && t.a.picture != shown) {
            ++pictures;
            shown = t.a.picture;
        }
    }
    const auto fast = t.b.sys->videoFrameCounts();
    std::printf("[fast-video] sprites: %u partial frames over %d blocks, %d distinct pictures\n",
                fast[2] - partialBefore, kTo - kFrom, pictures);
    CHECK(pictures >= 10);                  // the sprites moved on screen
    CHECK(fast[2] - partialBefore >= 10);   // and their frames were partial ones
    for (int b = kTo; b < kSessionBlocks; ++b) {
        const Step s = sessionStep(b);
        t.block(s.midi, s.presses);
        INFO("block " << b);
        expectSame(t);
    }
}

namespace {

// Steps both cores, an instruction at a time, until the fast one is on `line` of a lite frame, between dots `from` and
// `to`, with rendering on; false if it never got there.
bool stepToLiteLine(Twin& t, int line, std::uint32_t from, std::uint32_t to) {
    for (int i = 0; i < 200000; ++i) {
        const rp::PpuState p = ppuOf(*t.b.sys);
        if (t.b.sys->videoFrameKind() == 0 && p.scanline == line && p.cycle >= from && p.cycle <= to &&
            (p.mask & 0x18) != 0)
            return true;
        t.both([](MesenNesSystem& s) { s.stepInstruction(); });
    }
    return false;
}

void requireSamePpuPosition(Twin& t) {
    const rp::PpuState a = ppuOf(*t.a.sys);
    const rp::PpuState b = ppuOf(*t.b.sys);
    REQUIRE(a.scanline == b.scanline);
    REQUIRE(a.cycle == b.cycle);
}

}  // namespace

TEST_CASE("MMC5 sees a lite frame's first line in frame from the stock dot", "[nes][fast-video]") {
    // MMC5 sets its in-frame flag at the first nametable fetch after it detects a line start (the attribute read at
    // dot 3): dot 9 of line 0 on the stock PPU, so a lite line must keep that fetch. The CPU sees the flag as $5204
    // bit 6, and an ExRAM write in modes 0 and 1 stores 0 out of frame.
    REQUIRE(rp::deterministic());
    Twin t(readRom("bliptoaster-mmc5.nes"), NesVideo::Fast, NesTriangle::Exact);
    const int next = runToMidLiteFrame(t, 460);
    REQUIRE(next > 0);
    REQUIRE(stepToLiteLine(t, 0, 12, 300));
    requireSamePpuPosition(t);
    INFO("dot " << ppuOf(*t.b.sys).cycle);
    // A real read: it also acknowledges the scanline IRQ, which BlipToaster never enables; both cores take it alike.
    const auto statusA = t.a.sys->readCpuBus(0x5204);
    const auto statusB = t.b.sys->readCpuBus(0x5204);
    REQUIRE(statusA.has_value());
    REQUIRE(statusB.has_value());
    CHECK((*statusA & 0x40) != 0);  // the stock PPU is in frame
    CHECK((*statusB & 0x40) == (*statusA & 0x40));
    // ExRAM (mode 0, not mapped as a nametable by this build, so the picture does not move): the write is kept only in
    // frame. Mode 2 makes it CPU-readable for the check, at the same instant, and mode 0 comes straight back.
    t.both([](MesenNesSystem& s) { REQUIRE(s.writeCpuBus(0x5C10, 0x5A)); });
    t.both([](MesenNesSystem& s) { REQUIRE(s.writeCpuBus(0x5104, 2)); });
    const auto exA = t.a.sys->readCpuByte(0x5C10);
    const auto exB = t.b.sys->readCpuByte(0x5C10);
    t.both([](MesenNesSystem& s) { REQUIRE(s.writeCpuBus(0x5104, 0)); });
    REQUIRE(exA.has_value());
    REQUIRE(exB.has_value());
    CHECK(*exA == 0x5A);
    CHECK(*exB == *exA);
    for (int b = next; b < kSessionBlocks; ++b) {
        const Step s = sessionStep(b);
        t.block(s.midi, s.presses);
        INFO("block " << b);
        expectSame(t);
    }
}

TEST_CASE("rendering turned off on a lite frame's last line drops MMC5's in-frame flag on the stock cycle",
          "[nes][fast-video]") {
    // With rendering off the PPU stops reading, and MMC5 drops its in-frame flag 3 CPU cycles later. On a lite line the
    // busy hook stands in for the reads from dot 3 to 337; the write must end it, line 239 included.
    REQUIRE(rp::deterministic());
    Twin t(readRom("bliptoaster-mmc5.nes"), NesVideo::Fast, NesTriangle::Exact);
    const int next = runToMidLiteFrame(t, 460);
    REQUIRE(next > 0);
    REQUIRE(stepToLiteLine(t, 239, 20, 200));
    requireSamePpuPosition(t);
    const std::uint32_t wroteAt = ppuOf(*t.b.sys).cycle;
    const std::uint8_t mask = ppuOf(*t.b.sys).mask;
    INFO("dot " << wroteAt);
    t.both([](MesenNesSystem& s) { REQUIRE(s.writeCpuBus(0x2001, 0x00)); });
    // Some instructions on, well past 3 CPU cycles (9 dots) and short of dot 337.
    while (ppuOf(*t.b.sys).cycle < wroteAt + 40) t.both([](MesenNesSystem& s) { s.stepInstruction(); });
    requireSamePpuPosition(t);
    REQUIRE(ppuOf(*t.b.sys).scanline == 239);
    REQUIRE(ppuOf(*t.b.sys).cycle < 330);
    const auto statusA = t.a.sys->readCpuBus(0x5204);
    const auto statusB = t.b.sys->readCpuBus(0x5204);
    REQUIRE(statusA.has_value());
    REQUIRE(statusB.has_value());
    CHECK((*statusA & 0x40) == 0);  // the stock PPU has stopped reading: out of frame
    CHECK((*statusB & 0x40) == (*statusA & 0x40));
    // Rendering back on in vblank, as the ROM left it.
    while (ppuOf(*t.b.sys).scanline < 241) t.both([](MesenNesSystem& s) { s.stepInstruction(); });
    requireSamePpuPosition(t);
    t.both([&](MesenNesSystem& s) { REQUIRE(s.writeCpuBus(0x2001, mask)); });
    // The frame the write tore: the stock PPU shows line 239 cut off at the write, fast video the last picture's line
    // (the bound docs/handheld-perf-design.md section 3.3 states for a change landing on a line it was not drawing).
    for (int b = next; b < kSessionBlocks; ++b) {
        const Step s = sessionStep(b);
        t.block(s.midi, s.presses);
        INFO("block " << b);
        expectSame(t, b == next ? 239 : -1);
    }
}

TEST_CASE("a $2007 write MMC5's vertical split draws at its own scroll is drawn wherever the split shows it",
          "[nes][fast-video]") {
    // The split draws ExRAM rows at (line + $5201) mod 240, not where the main scroll would put them, so a nametable
    // write while it is on (or into a nametable mapped to ExRAM) cannot be planned as the rows of a partial frame.
    // BlipToaster's MMC5 build uses neither; both cores get the same: $2400 (off screen at its scroll) mapped to ExRAM,
    // and the split on over the left 8 columns, scrolled 64 lines, then $2007 writes into ExRAM through it in vblank.
    REQUIRE(rp::deterministic());
    Twin t(readRom("bliptoaster-mmc5.nes"), NesVideo::Fast, NesTriangle::Exact);
    constexpr int kFrom = 460, kTo = 516;  // the silent stretch, before the first button tap (520)
    for (int b = 0; b < kFrom; ++b) {
        const Step s = sessionStep(b);
        t.block(s.midi, s.presses);
        INFO("block " << b);
        expectSame(t);
    }
    const auto toVblank = [&] {
        bool landed = false;
        for (int i = 0; i < 40000 && !landed; ++i) {
            const int line = scanlineOf(t.b);
            landed = line >= 241 && line < 255;
            if (!landed) t.both([](MesenNesSystem& s) { s.stepInstruction(); });
        }
        REQUIRE(landed);
        requireSamePpuPosition(t);
    };
    const auto write = [&](std::uint16_t addr, std::uint8_t value) {
        t.both([&](MesenNesSystem& s) { REQUIRE(s.writeCpuBus(addr, value)); });
    };
    toVblank();
    write(0x5105, 0x48);  // $2400 -> ExRAM ($2000 stays CIRAM page 0, $2800/$2C00 as the ROM set them)
    write(0x5200, 0x88);  // split on, left of tile 8
    write(0x5201, 64);    // its scroll: ExRAM row r shows on screen row r - 8
    write(0x5202, 1);     // its 4 KB CHR bank: the font's
    const std::uint32_t fullBefore = t.b.sys->videoFrameCounts()[1];
    int pictures = 0, writes = 0;
    std::vector<std::uint32_t> shown;
    for (int b = kFrom; b < kTo; ++b) {
        if (b > kFrom + 4 && (b - kFrom) % 4 == 0) {
            const int k = (b - kFrom) / 4;
            toVblank();
            // t goes back after the write, so the frame's signature does not move and only the write plans the frame.
            const rp::PpuState p = ppuOf(*t.b.sys);
            REQUIRE(!p.writeToggle);
            REQUIRE((p.tmpVideoRamAddr & 0x4000) == 0);  // a $2006 pair can restore it
            const auto addr = static_cast<std::uint16_t>(0x2400 + (10 + k % 12) * 32 + k % 8);
            write(0x2006, static_cast<std::uint8_t>(addr >> 8));
            write(0x2006, static_cast<std::uint8_t>(addr));
            t.both([](MesenNesSystem& s) { s.stepInstruction(); });  // v takes t 3 dots after the second $2006 write
            write(0x2007, static_cast<std::uint8_t>(0x21 + 7 * k));
            write(0x2006, static_cast<std::uint8_t>(p.tmpVideoRamAddr >> 8));
            write(0x2006, static_cast<std::uint8_t>(p.tmpVideoRamAddr));
            REQUIRE(ppuOf(*t.b.sys).tmpVideoRamAddr == p.tmpVideoRamAddr);
            ++writes;
        }
        const Step s = sessionStep(b);
        t.block(s.midi, s.presses);
        INFO("block " << b);
        expectSame(t);
        if (t.a.published && t.a.picture != shown) {
            ++pictures;
            shown = t.a.picture;
        }
    }
    const auto fast = t.b.sys->videoFrameCounts();
    std::printf("[fast-video] mmc5 split: %d ExRAM writes, %d distinct pictures, %u full frames\n", writes, pictures,
                fast[1] - fullBefore);
    CHECK(pictures >= writes / 2);  // the writes showed
}

namespace {

// Step both cores an instruction at a time until core a's PPU is at a dot `at` accepts while core b is drawing a lite
// frame (the case a change has something to convert). The twins stay in step: fast video moves no CPU-visible timing.
template <class At>
void stepTo(Twin& t, At at) {
    for (int i = 0; i < 60000; ++i) {
        const rp::PpuState pa = ppuOf(*t.a.sys);
        if (at(pa.scanline, pa.cycle) && t.b.sys->videoFrameKind() == 0) {
            const rp::PpuState pb = ppuOf(*t.b.sys);
            REQUIRE(pb.scanline == pa.scanline);
            REQUIRE(pb.cycle == pa.cycle);
            return;
        }
        t.both([](MesenNesSystem& s) { s.stepInstruction(); });
    }
    FAIL("the PPU never reached the asked-for dot inside a lite frame");
}

const auto inVblank = [](std::int32_t y, std::uint32_t) { return y >= 241 && y <= 250; };

// The VRC6's six pattern-table bank registers R0-R5 ($D000-$D003, $E000-$E001) set to banks first..first+5 on both
// cores over the CPU bus. R6/R7 are left alone: some banking modes read them as nametable selects.
void switchChr(Twin& t, std::uint8_t first) {
    const std::uint16_t regs[] = {0xD000, 0xD001, 0xD002, 0xD003, 0xE000, 0xE001};
    for (int i = 0; i < 6; ++i) {
        t.both([&](MesenNesSystem& s) { REQUIRE(s.writeCpuBus(regs[i], static_cast<std::uint8_t>(first + i))); });
    }
}

// `blocks` blocks with no input, each compared; the first picture published after the call may differ in row `tornRow`
// alone (-1: none may), and only by keeping `before`'s row there, which is the bound: a line fast video was not drawing
// cannot be reproduced, so it shows the last picture. Whether core a's picture moved from `before`.
bool runCompared(Twin& t, int blocks, int tornRow, const std::vector<std::uint32_t>& before) {
    const std::uint64_t v0 = t.b.sys->framebuffer()->version();
    bool tornPending = tornRow >= 0;
    for (int b = 0; b < blocks; ++b) {
        t.block();
        const bool torn = tornPending && t.b.sys->framebuffer()->version() != v0;
        INFO("block " << b << (torn ? " (the torn frame)" : ""));
        expectSame(t, torn ? tornRow : -1);
        if (torn) {
            tornPending = false;
            if (tornRow >= 0) {
                REQUIRE(std::memcmp(&t.b.picture[tornRow * kWidth], &before[tornRow * kWidth],
                                    kWidth * sizeof(std::uint32_t)) == 0);
            }
        }
    }
    return t.a.picture != before;
}

void boot(Twin& t) {
    for (int b = 0; b < 150; ++b) {
        const Step s = sessionStep(b);
        t.block(s.midi, s.presses);
        INFO("boot block " << b);
        expectSame(t);
    }
    const std::vector<std::uint32_t> shown = t.a.picture;
    runCompared(t, 30, -1, shown);  // idle: the screen holds, fast video runs lite frames
}

// Three six-bank sets of bliptoaster-vrc6.nes's CHR whose data differ from each other and from the banks the screen
// shows: its baked default font (settings byte +12) is font 1, so the ROM boots with banks 8-15 mapped, not 0-7.
constexpr std::uint8_t kChrSets[3] = {16, 24, 0};

}  // namespace

TEST_CASE("a VRC6 CHR switch over the CPU bus between frames: the next frame is drawn in full with the new banks",
          "[nes][fast-video][mapping]") {
    REQUIRE(rp::deterministic());
    Twin t(readRom("bliptoaster-vrc6.nes"), NesVideo::Fast, NesTriangle::Exact);
    boot(t);
    const std::vector<std::uint32_t> before = t.a.picture;
    stepTo(t, inVblank);
    switchChr(t, kChrSets[0]);
    CHECK(runCompared(t, 6, -1, before));  // every row identical, and the switch changed the picture
}

TEST_CASE("a nametable written through getMemory, behind the PPU's back, still reaches the fast picture",
          "[nes][fast-video][external]") {
    REQUIRE(rp::deterministic());
    Twin t(readRom("bliptoaster.nes"), NesVideo::Fast, NesTriangle::Exact);
    boot(t);
    const std::vector<std::uint32_t> before = t.a.picture;
    stepTo(t, inVblank);
    t.both([](MesenNesSystem& s) {
        rp::MemoryAccessor nt = s.getMemory(rp::MemoryType::NametableRam, rp::AccessType::ReadWrite);
        REQUIRE(nt.valid());
        // Tile row 10 of the first nametable (screen lines 80-87 at scroll 0): every tile one index over.
        for (std::uint32_t x = 0; x < 32; ++x)
            nt.data()[10 * 32 + x] = static_cast<std::uint8_t>(nt.data()[10 * 32 + x] ^ 0x01);
    });
    CHECK(runCompared(t, 6, -1, before));
}

namespace {

// bliptoaster.nes (FME-7, iNES 1.0, no trainer) as a CHR-RAM cart: the CHR-ROM count zeroed and the CHR data cut, so
// Mesen gives it 8 KB of CHR-RAM, which the ROM's font bank selects (pages 8-15) wrap onto.
std::vector<std::uint8_t> chrRamBlipToaster() {
    std::vector<std::uint8_t> rom = readRom("bliptoaster.nes");
    REQUIRE(rom.size() == 16u + rom[4] * 0x4000u + rom[5] * 0x2000u);
    REQUIRE((rom[6] & 0x04) == 0);
    rom.resize(16u + rom[4] * 0x4000u);
    rom[5] = 0;
    return rom;
}

// The font the ROM shows (font 1, its baked default) from bliptoaster.nes's CHR-ROM.
std::vector<std::uint8_t> shownFont() {
    const std::vector<std::uint8_t> rom = readRom("bliptoaster.nes");
    const std::size_t chr = 16u + rom[4] * 0x4000u;
    return std::vector<std::uint8_t>(rom.begin() + static_cast<std::ptrdiff_t>(chr + 0x2000),
                                     rom.begin() + static_cast<std::ptrdiff_t>(chr + 0x4000));
}

// The Edio FIFO at $40F0 / $40F1 / $40FF, driven over the CPU bus as a ROM drives it (edn8-pro-pub edio/everdrive.c).
struct Edio {
    MesenNesSystem& s;
    void tx(std::uint8_t b) { REQUIRE(s.writeCpuBus(0x40F0, b)); }
    void cmd(std::uint8_t c) {
        for (std::uint8_t b :
             {std::uint8_t{'+'}, static_cast<std::uint8_t>('+' ^ 0xFF), c, static_cast<std::uint8_t>(c ^ 0xFF)})
            tx(b);
    }
    void u32(std::uint32_t v) {
        for (int i = 0; i < 4; ++i) tx(static_cast<std::uint8_t>(v >> (8 * i)));
    }
    void str(const char* p) {
        const auto n = static_cast<std::uint16_t>(std::strlen(p));
        tx(static_cast<std::uint8_t>(n & 0xFF));
        tx(static_cast<std::uint8_t>(n >> 8));
        for (; *p; ++p) tx(static_cast<std::uint8_t>(*p));
    }
    // The reply bytes waiting, popped as the ROM pops them, so none is left for the ROM to read as MIDI.
    std::vector<std::uint8_t> rx() {
        std::vector<std::uint8_t> out;
        while (*s.readCpuBus(0x40F1) != 0x80) out.push_back(*s.readCpuBus(0x40F0));
        return out;
    }
    void status() {
        cmd(0x10);  // CMD_STATUS
        REQUIRE(rx() == std::vector<std::uint8_t>{0x00, 0xA5});
    }
};

}  // namespace

TEST_CASE("CHR-RAM the N8 cart's DMA writes, behind the PPU's back, still reaches the fast picture",
          "[nes][fast-video][external]") {
    REQUIRE(rp::deterministic());
    Twin t(chrRamBlipToaster(), NesVideo::Fast, NesTriangle::Exact);
    boot(t);
    const std::vector<std::uint32_t> before = t.a.picture;
    const std::vector<std::uint8_t> font = shownFont();
    stepTo(t, inVblank);
    t.both([&](MesenNesSystem& s) {
        Edio e{s};
        e.rx();  // whatever the ROM left unread (both cores alike)
        // The font onto the core's card (each core has a scratch card of its own), then back into CHR-RAM by
        // CMD_F_FRD_MEM: the MCU writes cartridge memory directly, the PPU sees no write.
        e.cmd(0xC9);  // CMD_F_FOPN
        e.tx(0x02 | 0x08 | 0x80);  // FA_WRITE | FA_CREATE_ALWAYS | FS_MAKEPATH
        e.str("/font.chr");
        e.status();
        e.cmd(0xCC);  // CMD_F_FWR
        e.u32(static_cast<std::uint32_t>(font.size()));
        for (std::size_t at = 0; at < font.size(); at += 1024) {  // an ack before each 1 KB block (ACK_BLOCK_SIZE)
            REQUIRE(e.rx() == std::vector<std::uint8_t>{0x00});
            for (std::size_t i = at; i < at + 1024 && i < font.size(); ++i) e.tx(font[i]);
        }
        e.status();
        e.cmd(0xCE);  // CMD_F_FCLOSE
        e.status();
        e.cmd(0xC9);
        e.tx(0x01);  // FA_READ
        e.str("/font.chr");
        e.status();
        e.cmd(0xCB);  // CMD_F_FRD_MEM: address, length, the arm write to $40FF, the exec write to $40F0
        e.u32(rp::PI_ADDR_CHR_RAM);
        e.u32(static_cast<std::uint32_t>(font.size()));
        REQUIRE(s.writeCpuBus(0x40FF, 0x02));
        e.tx(0x00);
        REQUIRE(e.rx().empty());  // the payload went to memory, not to the FIFO
    });
    CHECK(runCompared(t, 6, -1, before));  // every row identical, and the font appeared
}

TEST_CASE("the sprite-limit knob switched on a still screen reaches the fast picture", "[nes][fast-video][external]") {
    // Ten sprites on one line, set over the CPU bus in vblank as the sprite case does: the stock PPU draws eight of
    // them. Lifting the limit draws the other two, with nothing in the PPU's registers or OAM moving.
    REQUIRE(rp::deterministic());
    Twin t(readRom("bliptoaster.nes"), NesVideo::Fast, NesTriangle::Exact);
    boot(t);
    const std::vector<std::uint32_t> blank = t.a.picture;
    stepTo(t, inVblank);
    std::vector<std::pair<std::uint16_t, std::uint8_t>> writes = {{0x2001, 0x1E}, {0x2003, 0}};
    for (std::uint8_t i = 0; i < 10; ++i) {
        for (std::uint8_t v : {std::uint8_t{100}, static_cast<std::uint8_t>(0x41 + i), std::uint8_t{0},
                               static_cast<std::uint8_t>(16 + i * 20)})
            writes.push_back({0x2004, v});
    }
    writes.push_back({0x2003, 0});  // OAMADDR back at 0, as the frames before left it
    for (const auto& w : writes) t.both([&](MesenNesSystem& s) { REQUIRE(s.writeCpuBus(w.first, w.second)); });
    REQUIRE(runCompared(t, 6, -1, blank));  // the sprites showed
    const std::vector<std::uint32_t> eight = t.a.picture;
    runCompared(t, 10, -1, eight);  // the screen holds: lite frames again
    stepTo(t, inVblank);
    t.both([](MesenNesSystem& s) { s.setRemoveSpriteLimit(true); });
    CHECK(runCompared(t, 6, -1, eight));  // every row identical, and the ninth and tenth sprites appeared
}

namespace {

// Eight 8x8 sprites in OAM slots 56-63: Y 95 and 103 (an 8x8 sprite at Y shows on lines Y+1..Y+8, so lines 96-111),
// tiles kSpriteTile.., across the middle of the screen. Written over the CPU bus ($2003 / $2004) in vblank and, when
// the ROM re-sends OAM by DMA from a page of work RAM, into that page too, so they stay.
constexpr std::uint8_t kSpriteTile = 0x10;

std::array<std::uint8_t, 32> spriteBytes() {
    std::array<std::uint8_t, 32> b{};
    for (int i = 0; i < 8; ++i) {
        b[i * 4 + 0] = static_cast<std::uint8_t>(i < 4 ? 95 : 103);
        b[i * 4 + 1] = static_cast<std::uint8_t>(kSpriteTile + i);
        b[i * 4 + 2] = 0x00;
        b[i * 4 + 3] = static_cast<std::uint8_t>(64 + (i % 4) * 32);
    }
    return b;
}

void addSprites(Twin& t) {
    const auto bytes = spriteBytes();
    t.both([&](MesenNesSystem& s) {
        rp::MemoryAccessor oam = s.getMemory(rp::MemoryType::OAM, rp::AccessType::Read);
        rp::MemoryAccessor ram = s.getMemory(rp::MemoryType::Ram, rp::AccessType::ReadWrite);
        REQUIRE(oam.valid());
        REQUIRE(ram.valid());
        int page = -1;
        for (int p = 0; p < 8 && page < 0; ++p)
            if (std::memcmp(ram.data() + p * 256, oam.data(), 256) == 0) page = p;
        for (std::size_t k = 0; k < bytes.size(); ++k) {
            REQUIRE(s.writeCpuBus(0x2003, static_cast<std::uint8_t>(224 + k)));
            REQUIRE(s.writeCpuBus(0x2004, bytes[k]));
            if (page >= 0) ram.data()[page * 256 + 224 + k] = bytes[k];
        }
        REQUIRE(s.writeCpuBus(0x2003, 0x00));
    });
}

bool spritesStillThere(Twin& t) {
    const auto bytes = spriteBytes();
    rp::MemoryAccessor oam = t.a.sys->getMemory(rp::MemoryType::OAM, rp::AccessType::Read);
    return oam.valid() && std::memcmp(oam.data() + 224, bytes.data(), bytes.size()) == 0;
}

}  // namespace

TEST_CASE("a VRC6 CHR switch mid-frame draws every line after the one it lands on as the stock PPU does",
          "[nes][fast-video][mid-frame]") {
    REQUIRE(rp::deterministic());
    Twin t(readRom("bliptoaster-vrc6.nes"), NesVideo::Fast, NesTriangle::Exact);
    boot(t);

    // Sprites over lines 96-111: a line's sprites are evaluated and fetched on the line before it, which is what the
    // replay and the late rule are about, so they must be pixels the comparison sees.
    const std::vector<std::uint32_t> noSprites = t.a.picture;
    stepTo(t, inVblank);
    t.both([](MesenNesSystem& s) { REQUIRE(s.writeCpuBus(0x2001, 0x1E)); });  // sprites on: BlipToaster leaves them off
    addSprites(t);
    runCompared(t, 6, -1, noSprites);
    for (int row : {101, 102}) {
        INFO("row " << row);
        REQUIRE(std::memcmp(&t.a.picture[row * kWidth], &noSprites[row * kWidth], kWidth * sizeof(std::uint32_t)) != 0);
    }
    runCompared(t, 20, -1, t.a.picture);  // lite frames again

    // Where on line 100 the switch lands, and the one row the fast core's torn frame may differ in.
    struct Case {
        std::uint32_t from, to;
        std::uint8_t  chr;
        int           tornRow;
        const char*   what;
    };
    const Case cases[] = {
        {1, 64, kChrSets[1], 100,
         "before line 100's sprite evaluation: line 100 keeps the last picture, 101 on are drawn"},
        {120, 200, kChrSets[2], 100,
         "inside it: replayed, so line 101's sprites are the stock ones; line 100 keeps the last picture"},
        {257, 320, kChrSets[0], 101,
         "in its horizontal blank: line 100 is out, line 101 keeps the last picture, 102 on are drawn"},
    };
    for (const Case& c : cases) {
        INFO(c.what);
        REQUIRE(spritesStillThere(t));
        const std::vector<std::uint32_t> before = t.a.picture;
        stepTo(t, [&](std::int32_t y, std::uint32_t dot) { return y == 100 && dot >= c.from && dot <= c.to; });
        const std::uint32_t conversions = t.b.sys->videoFrameCounts()[3];
        switchChr(t, c.chr);
        CHECK(t.b.sys->videoFrameCounts()[3] == conversions + 1);  // the switch itself turned the lite frame partial
        CHECK(runCompared(t, 6, c.tornRow, before));
        runCompared(t, 20, -1, t.a.picture);
    }
}

namespace {

// The frames the fast core has planned since power-on: lite + full + partial + the lite ones a change converted.
std::uint32_t plannedFrames(MesenNesSystem& s) {
    const auto c = s.videoFrameCounts();
    return c[0] + c[1] + c[2] + c[3];
}

// Steps both cores, an instruction at a time, until the fast core has planned one more frame; returns that frame's
// kind (0 lite, 1 full, 2 partial). A frame's plan is made at dot 0 of its pre-render line, so nothing else can
// plan.
std::uint8_t nextFrameKind(Twin& t) {
    const std::uint32_t before = plannedFrames(*t.b.sys);
    for (int i = 0; i < 200000; ++i) {
        if (plannedFrames(*t.b.sys) > before) return t.b.sys->videoFrameKind();
        t.both([](MesenNesSystem& s) { s.stepInstruction(); });
    }
    FAIL("no frame was planned");
    return 0xFF;
}

// One $2006 address / $2007 value pair over the CPU bus, in vblank, with the frame's t (part of its signature)
// restored.
void writeVram(Twin& t, std::uint16_t addr, std::uint8_t value) {
    const rp::PpuState p = ppuOf(*t.a.sys);
    REQUIRE(!p.writeToggle);
    REQUIRE((p.tmpVideoRamAddr & 0x4000) == 0);
    const auto write = [&](std::uint16_t a, std::uint8_t v) {
        t.both([&](MesenNesSystem& s) { REQUIRE(s.writeCpuBus(a, v)); });
    };
    write(0x2006, static_cast<std::uint8_t>(addr >> 8));
    write(0x2006, static_cast<std::uint8_t>(addr));
    t.both([](MesenNesSystem& s) { s.stepInstruction(); });  // v takes t 3 dots after the second $2006 write
    write(0x2007, value);
    write(0x2006, static_cast<std::uint8_t>(p.tmpVideoRamAddr >> 8));
    write(0x2006, static_cast<std::uint8_t>(p.tmpVideoRamAddr));
    REQUIRE(ppuOf(*t.b.sys).tmpVideoRamAddr == p.tmpVideoRamAddr);
}

// The other 0/1 the CIRAM byte at nametable address `addr` (of the first nametable) does not hold, so a $2007 write of
// it changes a byte.
std::uint8_t flippedNametableByte(Twin& t, std::uint16_t addr) {
    rp::MemoryAccessor nt = t.a.sys->getMemory(rp::MemoryType::NametableRam, rp::AccessType::Read);
    REQUIRE(nt.valid());
    REQUIRE(nt.size() >= 0x400);
    return static_cast<std::uint8_t>(nt.data()[addr & 0x3FF] ^ 0x01);
}

}  // namespace

TEST_CASE("a $2007 nametable write to a page that is also pattern data is planned as a full frame",
          "[nes][fast-video][mapping]") {
    // A nametable byte written through $2007 reaches the one tile row the scroll maps it to, so a frame whose only
    // change it is draws that row (a partial frame). Unless some page of $2000-$2FFF is the same memory as a page of
    // $0000-$1FFF: then the byte is also tile data, which any line drawn from those patterns shows, and the frame must
    // be planned full. N163 reaches that: $8000 = $E0 maps CIRAM page 0 into the pattern slot at $0000-$03FF, so tiles
    // 0-63 read the first nametable's bytes. BlipToaster's N163 build is a mapper 19 (NamcoVariant::Namco163, low CHR
    // NT mode off), so the register takes it. The picture-level difference needs a ROM that shows a tile whose data
    // the write lands in, which none in repo does on demand: the rule is held here by the planned frame's kind.
    REQUIRE(rp::deterministic());
    Twin t(readRom("bliptoaster-n163.nes"), NesVideo::Fast, NesTriangle::Exact);
    boot(t);

    // Without the alias: CIRAM alone behind the write, so one tile row moves and the frame is partial.
    stepTo(t, inVblank);
    const std::uint16_t addr = static_cast<std::uint16_t>(0x2000 + 10 * 32 + 3);  // tile row 10, screen lines 80-87
    writeVram(t, addr, flippedNametableByte(t, addr));
    CHECK(nextFrameKind(t) == 2);  // partial: the row the write reaches
    runCompared(t, 4, -1, t.a.picture);

    // CIRAM page 0 in the pattern slot: the same bytes are nametable and tiles 0-63, so the same write reaches every
    // line that draws one of them. The mapping move plans a full frame by itself, which settles the picture on both
    // cores.
    stepTo(t, inVblank);
    t.both([](MesenNesSystem& s) { REQUIRE(s.writeCpuBus(0x8000, 0xE0)); });
    runCompared(t, 4, -1, t.a.picture);

    // A CHR bank back in the slot: nothing aliases any more (and a full frame just ran, so the safety net cannot be
    // what plans the next one: the row plan does, as before).
    stepTo(t, inVblank);
    t.both([](MesenNesSystem& s) { REQUIRE(s.writeCpuBus(0x8000, 0x00)); });
    runCompared(t, 4, -1, t.a.picture);
    stepTo(t, inVblank);
    writeVram(t, addr, flippedNametableByte(t, addr));
    CHECK(nextFrameKind(t) == 2);  // partial again: the alias is what made it full
    runCompared(t, 4, -1, t.a.picture);

    // The alias back: the same write is pattern data too.
    stepTo(t, inVblank);
    t.both([](MesenNesSystem& s) { REQUIRE(s.writeCpuBus(0x8000, 0xE0)); });
    runCompared(t, 4, -1, t.a.picture);
    stepTo(t, inVblank);
    const auto fullBefore = t.b.sys->videoFrameCounts()[1];
    writeVram(t, addr, flippedNametableByte(t, addr));
    CHECK(nextFrameKind(t) == 1);  // full: the write is pattern data too
    CHECK(t.b.sys->videoFrameCounts()[1] == fullBefore + 1);
    runCompared(t, 4, -1, t.a.picture);
}

TEST_CASE("rendering turned on inside a lite frame's line draws every line after it", "[nes][fast-video][mid-frame]") {
    // Every PPU register write while lines -1..239 run counts, rendering on or off: the write that turns rendering ON
    // reaches WriteRam while the PPU still reads it as off, so a condition that tests rendering would let the frame
    // stay lite and show the backdrop for the rest of it. The ROM leaves $2001 alone in this stretch, so the test owns
    // it.
    REQUIRE(rp::deterministic());
    Twin t(readRom("bliptoaster.nes"), NesVideo::Fast, NesTriangle::Exact);
    constexpr int kFrom = 460, kTo = 516;  // the silent stretch, before the first button tap (520)
    int next = 0;
    const auto play = [&](int blocks) {
        for (int i = 0; i < blocks; ++i, ++next) {
            const Step s = sessionStep(next);
            t.block(s.midi, s.presses);
            INFO("block " << next);
            expectSame(t);
        }
    };
    play(kFrom);
    stepTo(t, inVblank);
    const std::vector<std::uint32_t> monitor = t.a.picture;
    t.both([](MesenNesSystem& s) { REQUIRE(s.writeCpuBus(0x2001, 0x00)); });  // rendering off: the backdrop
    play(6);
    const std::vector<std::uint32_t> backdrop = t.a.picture;
    REQUIRE(backdrop != monitor);  // the screen went blank, held equal on both cores

    // Line 100 of a lite (backdrop) frame: rendering back on. Stock draws the rest of this line and every line after
    // it; fast video cannot reproduce this line, so it keeps the last picture there.
    stepTo(t, [](std::int32_t y, std::uint32_t) { return y == 100; });
    const std::vector<std::uint32_t> before = t.a.picture;
    const std::uint32_t conversions = t.b.sys->videoFrameCounts()[3];
    t.both([](MesenNesSystem& s) { REQUIRE(s.writeCpuBus(0x2001, 0x1E)); });
    CHECK(t.b.sys->videoFrameCounts()[3] == conversions + 1);
    CHECK(runCompared(t, 6, 100, before));
    next += 6;
    play(kTo - next);
}

TEST_CASE("rendering turned on mid-line after a lite line skipped evaluation keeps the next line back",
          "[nes][fast-video][mid-frame]") {
    // A line that began event-only with rendering off ran no sprite evaluation, and with rendering off the stock PPU
    // ran none either: the counters and the secondary OAM that the full run after the conversion resumes from are the
    // ones
    // its last evaluated line left. Those need not be the stock PPU's: a partial frame leaves this core's evaluation at
    // the last line it drew (here line 103, with sprites in range), while the stock PPU went on to evaluate line 239,
    // where the secondary OAM ends cleared. Turning rendering on at dots 66-256 cannot be repaired by the replay
    // (rendering is still off when it runs), so the conversion is a late one: the next line becomes a prep line that
    // keeps the last picture, and drawing resumes after it instead of showing the other state's sprites.
    REQUIRE(rp::deterministic());
    Twin t(readRom("bliptoaster.nes"), NesVideo::Fast, NesTriangle::Exact);
    boot(t);

    // Sprites over lines 96-111 with the screen held still. The frame the mask write below plans is full, so this core
    // evaluates every line of it, as the stock PPU does.
    const std::vector<std::uint32_t> noSprites = t.a.picture;
    stepTo(t, inVblank);
    t.both([](MesenNesSystem& s) { REQUIRE(s.writeCpuBus(0x2001, 0x1E)); });  // sprites on: BlipToaster leaves them off
    addSprites(t);
    runCompared(t, 6, -1, noSprites);

    // One sprite moved in vblank plans a partial frame that draws its old lines 96-103 (and its new ones), so the last
    // line this core evaluates is 103, where the four Y=103 sprites are in range: the secondary OAM it stops on holds
    // them, while the stock PPU, which evaluated every line since, stops the frame with line 239's cleared one.
    const auto setSpriteY = [&](std::uint8_t slot, std::uint8_t y) {
        t.both([&](MesenNesSystem& s) {
            rp::MemoryAccessor oam = s.getMemory(rp::MemoryType::OAM, rp::AccessType::Read);
            rp::MemoryAccessor ram = s.getMemory(rp::MemoryType::Ram, rp::AccessType::ReadWrite);
            REQUIRE(oam.valid());
            REQUIRE(ram.valid());
            int page = -1;  // the work-RAM page the ROM re-sends OAM from, so the move stays
            for (int p = 0; p < 8 && page < 0; ++p)
                if (std::memcmp(ram.data() + p * 256, oam.data(), 256) == 0) page = p;
            REQUIRE(s.writeCpuBus(0x2003, static_cast<std::uint8_t>(slot * 4)));
            REQUIRE(s.writeCpuBus(0x2004, y));
            REQUIRE(s.writeCpuBus(0x2003, 0x00));
            if (page >= 0) ram.data()[page * 256 + slot * 4] = y;
        });
    };
    stepTo(t, inVblank);
    setSpriteY(56, 0);
    runCompared(t, 4, -1, t.a.picture);

    // Rendering off in vblank: the frame it plans is full (the mask is in a frame's signature), then lite backdrops.
    stepTo(t, inVblank);
    t.both([](MesenNesSystem& s) { REQUIRE(s.writeCpuBus(0x2001, 0x00)); });
    runCompared(t, 6, -1, t.a.picture);

    // Line 100 of a lite backdrop frame, inside sprite evaluation's dots: rendering back on.
    stepTo(t, [](std::int32_t y, std::uint32_t dot) { return y == 100 && dot >= 120 && dot <= 200; });
    const std::vector<std::uint32_t> before = t.a.picture;
    const std::uint32_t conversions = t.b.sys->videoFrameCounts()[3];
    t.both([](MesenNesSystem& s) { REQUIRE(s.writeCpuBus(0x2001, 0x1E)); });
    CHECK(t.b.sys->videoFrameCounts()[3] == conversions + 1);
    // The frame the write tore: line 100 keeps the last picture (the stock PPU draws the rest of it), line 101 keeps
    // it too (its sprites come from the evaluation state above, which only a late conversion keeps out of the
    // picture), and nothing else differs. The frame after is full and is both cores' own.
    std::uint64_t seenVersion = t.b.sys->framebuffer()->version();
    int pictures = 0;
    for (int b = 0; b < 12 && pictures < 2; ++b) {
        t.block();
        if (t.b.sys->framebuffer()->version() == seenVersion) continue;
        seenVersion = t.b.sys->framebuffer()->version();
        ++pictures;
        INFO("block " << b << ", picture " << pictures);
        REQUIRE(std::memcmp(t.a.left.data(), t.b.left.data(), kFrames * sizeof(float)) == 0);
        REQUIRE(std::memcmp(t.a.right.data(), t.b.right.data(), kFrames * sizeof(float)) == 0);
        REQUIRE(t.a.published == t.b.published);
        if (pictures == 2) {
            expectSame(t);
            break;
        }
        for (const std::uint32_t row : differingRows(t.a, t.b)) {
            INFO("row " << row);
            REQUIRE((row == 100 || row == 101));
        }
        REQUIRE(std::memcmp(&t.b.picture[101 * kWidth], &before[101 * kWidth], kWidth * sizeof(std::uint32_t)) == 0);
        REQUIRE(std::memcmp(&t.a.picture[101 * kWidth], &before[101 * kWidth], kWidth * sizeof(std::uint32_t)) != 0);
    }
    REQUIRE(pictures == 2);
}
