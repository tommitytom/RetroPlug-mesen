// The Mesen nodes (rp.mesen.nes, .sms, .gba) held against their cores, through the SDK's node rig over this package
// alone: a core run through its graph node must render exactly what an identical core renders driven directly through
// prepareForBlock / stepIfBelowTarget / finishBlock into zeroed lanes, bit for bit, across block sizes (both power on
// in the same state, the determinism object the binary links). So are the node's settings: each knob must reach the
// core as the core's own setter, called directly at the start of the block of the plan that carries it, or at
// activation; a document that omits one leaves the core as it was; a document naming a construct-time field's
// fallback builds the core a document naming none builds (the fallbacks read out of this package's TS); a refused
// document applies nothing. Its params must reach the core before its first block and each change at the start of the
// block it lands in, clamped to their ranges when a wire carries them. A node built from its ROM, savestate and
// battery resources renders what a core built from the same bytes renders. The edits' allocations on the block thread
// are held against a control's.
//
// The GBA case needs a ROM no public repository carries (nanoloop), read from RETROPLUG_RESOURCES_DIR, and SKIPs
// without it.
//
// Moved from RetroPlug's SystemNode.test.cpp (part 3b-4).

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "MesenNodeRig.hpp"
#include "MesenTestRoms.hpp"
#include "graph/CanonicalJson.hpp"
#include "graph/CountingAllocator.hpp"
#include "graph/rp_node.h"
#include "system/SystemBase.hpp"
#include "system/mesen/InputTypes.hpp"  // GbaButton, SmsButton
#include "system/mesen/MesenGbaConfig.hpp"
#include "system/mesen/MesenGbaSystem.hpp"
#include "system/mesen/MesenNesConfig.hpp"
#include "system/mesen/MesenNesSystem.hpp"
#include "system/mesen/MesenSmsConfig.hpp"
#include "system/mesen/MesenSmsSystem.hpp"
#include "testing/NodeRig.hpp"
#include "testing/SettingsOracle.hpp"
#include "testing/SystemTwin.hpp"

using namespace mesentest;

namespace {

using rp::testing::compare;
using rp::testing::Direct;
using rp::testing::kNever;
using rp::testing::Lanes;
using rp::testing::once;

bool sounds(const Direct& d) { return d.sounded; }

// The NES's export mode, as the label its node reads.
const char* nesMode(std::uint32_t mode) {
    switch (mode) {
        case 1: return R"("channelExportMode":"stereoModPins")";
        case 2: return R"("channelExportMode":"pinsPlusRef")";
        case 3: return R"("channelExportMode":"individualMono")";
        default: return "";
    }
}

// What sms() builds: FM off, its SMDJ4 battery as an `sram` seed, and the ROM's stem (the battery a staged Master
// System file takes its name from).
std::string smsNode(rp::testing::NodeRig& rig, SystemId id, const std::string& extra = "") {
    const std::uint32_t sram = rig.put("sram", smsBattery());
    return rig.boot("rp.mesen.sms", id, R"("enableFm":false,"romName":"smsggdj_v0_45","sram":"res:)" +
                                            std::to_string(sram) + "\"" + (extra.empty() ? "" : "," + extra));
}

// The resource id a byte block goes in as.
std::uint32_t resource(rp::testing::NodeRig& rig, const char* type, std::vector<std::uint8_t> bytes) {
    return rig.put(type, std::move(bytes));
}

// BlipToaster ignores MIDI for about a second after power-on (parity/scenes.ts BOOT_MS): send both cores
// the same note once `seconds` have rendered (1.5 s for it, whose boot that is; a console with none passes less).
std::function<void(std::uint64_t)> afterBoot(SystemBase& a, SystemBase& b, double seconds = 1.5) {
    // The cores by pointer: a lambda that captured the references themselves would keep the stack slots of this call,
    // not the cores.
    return [a = &a, b = &b, seconds, sent = false](std::uint64_t at) mutable {
        if (sent || at < static_cast<std::uint64_t>(seconds * kRate)) return;
        noteOn(*a, 0, 60);
        noteOn(*b, 0, 60);
        sent = true;
    };
}

// parity/scenes.ts smsStart: smsggdj boots a blank song, so once it is up (about 2.5 s) the metronome song (the
// bytes smsSyncSong.ts' buildMetronomeBlock sets that a blank one does not) is poked into work RAM and
// PAUSE is held to start it. Both cores get the same pokes and presses at the same block. The hold is
// 0.6 s because press and release are gated on block starts: an 8192-frame block can carry the clock past
// both thresholds, so a 100 ms hold (parity cuts its blocks at exactly those times) shrinks to one 64-frame
// block, shorter than the video frame the pause line is sampled on.
void pokeMetronome(SystemBase& s) {
    auto ram = s.getMemory(rp::MemoryType::Ram, rp::AccessType::ReadWrite);
    REQUIRE(ram.valid());
    constexpr std::size_t kPhrases = 256, kChains = 3584, kSong = 4864;
    for (std::size_t step = 0; step < 16; step += 4) {
        const std::uint8_t hit[] = {0x0d, 0x00, 0x00, 0x00}, kill[] = {0x00, 0xff, 0x01, 0x00};
        std::memcpy(ram.data() + kPhrases + step * 4, hit, 4);
        std::memcpy(ram.data() + kPhrases + (step + 1) * 4, kill, 4);
    }
    std::memset(ram.data() + kChains, 0, 16 * 2);  // chain 0: phrase 0, sixteen times
    for (std::size_t row = 0; row < 8; ++row) ram.data()[kSong + row * 4] = 0;  // channel 0 plays chain 0
}

std::function<void(std::uint64_t)> smsStart(SystemBase& a, SystemBase& b) {
    // The cores by pointer, as afterBoot keeps them.
    return [a = &a, b = &b, stage = 0](std::uint64_t at) mutable {
        const auto pause = static_cast<std::uint8_t>(SmsButton::Start);
        if (stage == 0 && at >= static_cast<std::uint64_t>(3.0 * kRate)) {
            for (SystemBase* s : {a, b}) {
                pokeMetronome(*s);
                s->pressButton(pause, true);
            }
            stage = 1;
        } else if (stage == 1 && at >= static_cast<std::uint64_t>(3.6 * kRate)) {
            a->pressButton(pause, false);
            b->pressButton(pause, false);
            stage = 2;
        }
    };
}

// A lone NES node with `ports` (output ports of rp.mesen.nes) wired to mono host channels in order, driven
// against an identical core in `mode`; `lanes` is the direct core's host channel per finishBlock lane.
void nesTapCase(std::uint32_t mode, const std::vector<std::string>& ports, std::size_t channels,
                const std::vector<int>& lanes) {
    auto rig = mesenRig();
    auto direct = nes(1, mode);
    std::string wires, buses;
    for (std::size_t k = 0; k < ports.size(); ++k) {
        wires += std::string(k ? "," : "") + R"({"from":"nes.)" + ports[k] + R"(","to":"out.out.)" +
                 std::to_string(k + 1) + R"("})";
        buses += std::string(k ? "," : "") + "1";
    }
    REQUIRE(rig.set(R"({"nodes":[{"id":"nes","type":"rp.mesen.nes","settings":{)" +
                    rig.boot("rp.mesen.nes", 1, nesMode(mode)) +
                    R"(}},{"id":"out","type":"rp.host.audio-out","settings":{"buses":[)" + buses + R"(]}}],"wires":[)" +
                    wires + "]}")
                .ok);
    SystemBase* const graphCore = rig.builtCore(1);
    REQUIRE(graphCore != nullptr);
    Direct d({direct.get()}, channels, {lanes});
    CHECK(compare(rig, d, 3.0, afterBoot(*direct, *graphCore)) == "");
    CHECK(sounds(d));
}

// Run the plan's blocks on this thread: `blocks` of `frames`, into a stereo pair.
void run(rp::testing::NodeRig& rig, std::uint32_t frames = 512, int blocks = 1) {
    Lanes out(2);
    const rp_transport t{kRate, 120.0, 0.0, 0};
    for (int b = 0; b < blocks; ++b) rig.host->processBlock(frames, t, out.ptrs.data(), 2);
}

// The TS settings oracle (testing/SettingsOracle.hpp, the SDK's) over the sources the configure lists (this package's
// ts/*.ts) and the package root their names resolve against.
const rp::testing::SettingsOracle& oracle() {
    static const rp::testing::SettingsOracle instance(RP_SETTINGS_TS_LIST, RP_SETTINGS_TS_ROOT);
    return instance;
}
std::vector<rp::testing::TsConstructField> tsConstructFields(const std::string& type) {
    return oracle().tsConstructFields(type);
}
using rp::testing::constructJson;

}  // namespace

TEST_CASE("a lone NES node renders its mix, and its pins when tapped, bit for bit", "[mesen][mesen-node]") {
    SECTION("mix") {
        auto rig = mesenRig();
        auto direct = nes(1, 0);
        REQUIRE(rig.set(R"({"nodes":[{"id":"nes","type":"rp.mesen.nes","settings":{)" + rig.boot("rp.mesen.nes", 1) +
                        R"(}},{"id":"out","type":"rp.host.audio-out","settings":{"buses":[2]}}],
                            "wires":[{"from":"nes.mix","to":"out.out.1-2"}]})").ok);
        SystemBase* const graphCore = rig.builtCore(1);
        REQUIRE(graphCore != nullptr);
        Direct d({direct.get()}, 2, {{0, 1}});
        CHECK(compare(rig, d, 3.0, afterBoot(*direct, *graphCore)) == "");
        CHECK(sounds(d));
    }
    SECTION("pins") {
        auto rig = mesenRig();
        auto direct = nes(1, 1);
        REQUIRE(rig.set(R"({"nodes":[{"id":"nes","type":"rp.mesen.nes","settings":{)" +
                        rig.boot("rp.mesen.nes", 1, nesMode(1)) +
                        R"(}},{"id":"out","type":"rp.host.audio-out","settings":{"buses":[1,1,1]}}],
                            "wires":[{"from":"nes.pins.pulse","to":"out.out.1"},{"from":"nes.pins.tnd","to":"out.out.2"},
                                     {"from":"nes.pins.expansion","to":"out.out.3"}]})").ok);
        SystemBase* const graphCore = rig.builtCore(1);
        REQUIRE(graphCore != nullptr);
        Direct d({direct.get()}, 3, {{0, 0, 1, 1, 2, 2}});  // a mono stream's two lanes are one buffer
        CHECK(compare(rig, d, 3.0, afterBoot(*direct, *graphCore)) == "");
        CHECK(sounds(d));
    }
}

TEST_CASE("a lone SMS node renders its core's mix bit for bit", "[mesen][mesen-node]") {
    auto rig = mesenRig();
    auto direct = sms(1);
    REQUIRE(rig.set(R"({"nodes":[{"id":"sms","type":"rp.mesen.sms","settings":{)" + smsNode(rig, 1) +
                    R"(}},{"id":"out","type":"rp.host.audio-out","settings":{"buses":[2]}}],
                        "wires":[{"from":"sms.mix","to":"out.out.1-2"}]})").ok);
    SystemBase* const graphCore = rig.builtCore(1);
    REQUIRE(graphCore != nullptr);
    Direct d({direct.get()}, 2, {{0, 1}});
    CHECK(compare(rig, d, 5.0, smsStart(*direct, *graphCore)) == "");
    CHECK(sounds(d));
}

TEST_CASE("a lone NES node renders channel-export mode 2 (four pin streams, 8 lanes) bit for bit",
          "[mesen][mesen-node]") {
    nesTapCase(2, {"pins.pulse", "pins.tnd", "pins.expansion", "pins.mixref"}, 4, {0, 0, 1, 1, 2, 2, 3, 3});
}

TEST_CASE("a lone NES node renders channel-export mode 3 (five channel streams, 10 lanes) bit for bit",
          "[mesen][mesen-node]") {
    nesTapCase(3, {"channels.sq1", "channels.sq2", "channels.tri", "channels.noise", "channels.dmc"}, 5,
               {0, 0, 1, 1, 2, 2, 3, 3, 4, 4});
}

TEST_CASE("a NES node with its mix connected renders the mix even when the tap is armed", "[mesen][mesen-node]") {
    auto rig = mesenRig();
    auto direct = nes(1, 1);
    REQUIRE(rig.set(R"({"nodes":[{"id":"nes","type":"rp.mesen.nes","settings":{)" +
                    rig.boot("rp.mesen.nes", 1, nesMode(1)) +
                    R"(}},{"id":"out","type":"rp.host.audio-out","settings":{"buses":[2,1]}}],
                        "wires":[{"from":"nes.mix","to":"out.out.1-2"},{"from":"nes.pins.pulse","to":"out.out.3"}]})")
                .ok);
    SystemBase* const graphCore = rig.builtCore(1);
    REQUIRE(graphCore != nullptr);
    // Two lanes only, as on the narrow-host path: the connected pin is written as silence.
    Direct d({direct.get()}, 3, {{0, 1}});
    CHECK(compare(rig, d, 3.0, afterBoot(*direct, *graphCore)) == "");
    CHECK(sounds(d));
}

TEST_CASE("a NES node refuses a document whose knob is out of its range or spelt another way, applying none of it",
          "[mesen][mesen-node][settings]") {
    // Anything but the labels and ranges the node declares is refused with the document, the core as it was. Each
    // refused document names the live system, so a wrongly accepted one would change what is read back.
    auto rig = mesenRig();
    REQUIRE(rig.set(knobbed("rp.mesen.nes", rig.boot("rp.mesen.nes", 1))).ok);
    run(rig);
    const auto* const core = dynamic_cast<const MesenNesSystem*>(rig.builtCore(1));
    REQUIRE(core != nullptr);
    const MesenNesConfig before = core->config();
    for (const char* refused : {R"("apuLatencyMs":0.2)", R"("apuLatencyMs":7)", R"("region":"PAL")", R"("s5bNoise":1)",
                                R"("video":"auto")", R"("triangle":"auto")"}) {
        INFO(refused);
        CHECK(codes(rig.set(knobbed("rp.mesen.nes", rig.boot("rp.mesen.nes", 1, refused)))) == "settings-invalid");
    }
    // A knob a refused document leaked would land at the next block, so one runs before the core is read again: what
    // the refusals left unapplied is what they must not have applied.
    run(rig);
    CHECK(core->config().region == before.region);
    CHECK(core->config().apuLatencyMs == before.apuLatencyMs);
    CHECK(core->config().s5bNoise == before.s5bNoise);
}

TEST_CASE("each knob reaches its core at the start of the next block of the plan that carries it",
          "[mesen][mesen-node][settings]") {
    auto rig = mesenRig();
    REQUIRE(rig.set(knobbed("rp.mesen.nes", rig.boot("rp.mesen.nes", 1))).ok);
    const auto* const core = dynamic_cast<const MesenNesSystem*>(rig.builtCore(1));
    REQUIRE(core != nullptr);
    run(rig);
    const std::uint32_t window = core->apuFlushCycleLength();
    REQUIRE(core->config().s5bNoise == 1);  // MesenNesConfig's defaults, "n8"
    REQUIRE(core->config().mmc5PhaseReset == 1);
    REQUIRE(core->config().video == 0);
    REQUIRE(core->config().triangle == 0);
    REQUIRE(rig.set(knobbed("rp.mesen.nes", rig.boot(
                                                "rp.mesen.nes", 1,
                                                R"("region":"pal","removeSpriteLimit":true,"apuLatencyMs":3.5,)"
                                                R"("s5bNoise":"chip","mmc5PhaseReset":"chip",)"
                                                R"("video":"fast","triangle":"hold")")))
                .ok);
    CHECK(core->config().region == 0);
    run(rig);
    CHECK(core->config().region == static_cast<std::uint32_t>(NesRegion::Pal));
    CHECK(core->config().removeSpriteLimit);
    CHECK(core->config().apuLatencyMs == 3.5);
    CHECK(core->apuFlushCycleLength() != window);  // the live window, re-thresholded
    CHECK(core->config().s5bNoise == static_cast<std::uint32_t>(CartridgeAccuracy::Chip));
    CHECK(core->config().mmc5PhaseReset == static_cast<std::uint32_t>(CartridgeAccuracy::Chip));
    CHECK(core->config().video == static_cast<std::uint32_t>(NesVideo::Fast));
    CHECK(core->config().triangle == static_cast<std::uint32_t>(NesTriangle::Hold));
}

TEST_CASE("a NES knob restarts or resets its core only where the core's own setter does, in the block the plan lands",
          "[mesen][mesen-node][settings]") {
    // The graph core against a direct one given the same setter calls at the same block, bit for bit, and against a
    // control that hears none: where the knob is audible, the direct core differs from the control from that block on.
    std::uint64_t heard = kNever;

    auto rig = mesenRig();
    auto direct = nes(1, 0), control = nes(1, 0);
    REQUIRE(rig.set(knobbed("rp.mesen.nes", rig.boot("rp.mesen.nes", 1))).ok);
    SystemBase* const graphCore = rig.builtCore(1);
    REQUIRE(graphCore != nullptr);
    Direct d({direct.get()}, 2, {{0, 1}}), c({control.get()}, 2, {{0, 1}});
    auto note = [&, sent = false](std::uint64_t at) mutable {  // as afterBoot, to all three
        if (sent || at < static_cast<std::uint64_t>(1.5 * kRate)) return;
        for (SystemBase* s : {graphCore, static_cast<SystemBase*>(direct.get()), static_cast<SystemBase*>(control.get())})
            noteOn(*s, 0, 60);
        sent = true;
    };
    auto inPlace = once(2.0, [&] {
        REQUIRE(rig.set(knobbed("rp.mesen.nes", rig.boot(
                                                    "rp.mesen.nes", 1,
                                                    R"("removeSpriteLimit":true,"s5bNoise":"chip","mmc5PhaseReset":"chip")")))
                    .ok);
        direct->setRemoveSpriteLimit(true);
        direct->setS5bNoise(0);
        direct->setMmc5PhaseReset(0);
    });
    auto reset = once(3.0, [&] {
        REQUIRE(rig.set(knobbed("rp.mesen.nes", rig.boot(
                                                    "rp.mesen.nes", 1,
                                                    R"("removeSpriteLimit":true,"s5bNoise":"chip",)"
                                                    R"("mmc5PhaseReset":"chip","region":"pal")")))
                    .ok);
        direct->setRegion(static_cast<std::uint32_t>(NesRegion::Pal));
    });
    CHECK(compare(rig, d, 4.0, [&](std::uint64_t at) { note(at); inPlace(at); reset(at); }, &c, &heard) == "");
    // Nothing of the switches is heard; the reset is, from the block it landed in.
    CHECK(heard >= static_cast<std::uint64_t>(3.0 * kRate));
    CHECK(heard != kNever);
}

TEST_CASE("a region a document carries that the core already has resets it not at all",
          "[mesen][mesen-node][settings]") {
    // The core setter's own guard, reached mid-run: the document's value differs from the one the node applied last,
    // so the node applies it, and the core, already holding it through another path, must not reset.
    const auto built = [](SystemId id, std::uint32_t region) {
        MesenNesConfig cfg;
        cfg.romPath = RP_BLIPTOASTER_ROM_PATH;
        cfg.region = region;
        auto sys = std::make_unique<MesenNesSystem>(id, cfg, readFile(RP_BLIPTOASTER_ROM_PATH));
        sys->onActivate(kRate);
        return sys;
    };
    auto rig = mesenRig();
    auto direct = built(1, static_cast<std::uint32_t>(NesRegion::Pal));
    REQUIRE(rig.set(knobbed("rp.mesen.nes", rig.boot("rp.mesen.nes", 1, R"("region":"pal")"))).ok);
    auto* const core = dynamic_cast<MesenNesSystem*>(rig.builtCore(1));
    REQUIRE(core != nullptr);
    // The direct core was built as Pal too: the document's value is the build's, so neither applies it at activation.
    Direct d({direct.get()}, 2, {{0, 1}});
    auto note = afterBoot(*direct, *core);
    // Both cores are put on Ntsc by a path of their own, which the node's settings do not know about.
    auto elsewhere = once(0.5, [&] {
        core->setRegion(static_cast<std::uint32_t>(NesRegion::Ntsc));
        direct->setRegion(static_cast<std::uint32_t>(NesRegion::Ntsc));
    });
    // The next document carries ntsc, now a different value from the one it applied last, beside a knob that moves:
    // the node applies the region, and setRegion's guard is what keeps the core from resetting.
    auto moved = once(1.0, [&] {
        REQUIRE(rig.set(knobbed("rp.mesen.nes",
                                rig.boot("rp.mesen.nes", 1, R"("region":"ntsc","removeSpriteLimit":true)")))
                    .ok);
        direct->setRemoveSpriteLimit(true);
    });
    CHECK(compare(rig, d, 3.0, [&](std::uint64_t at) { note(at); elsewhere(at); moved(at); }) == "");
    CHECK(core->config().region == static_cast<std::uint32_t>(NesRegion::Ntsc));
    CHECK(core->config().removeSpriteLimit);
}

TEST_CASE("a NES node gives its core every knob its settings carry as it builds it, before the core first runs",
          "[mesen][mesen-node][settings]") {
    auto rig = mesenRig();
    REQUIRE(rig.set(knobbed("rp.mesen.nes",
                            rig.boot("rp.mesen.nes", 1, R"("region":"dendy","apuLatencyMs":2,"s5bNoise":"chip")")))
                .ok);
    const auto* const core = dynamic_cast<const MesenNesSystem*>(rig.builtCore(1));
    REQUIRE(core != nullptr);
    CHECK(core->config().region == static_cast<std::uint32_t>(NesRegion::Dendy));
    CHECK(core->config().apuLatencyMs == 2.0);
    CHECK(core->config().s5bNoise == 0);
    CHECK(core->config().mmc5PhaseReset == 1);  // absent: as built
}

TEST_CASE("a NES node built at ntscJapan, the Famicom's region, renders what a core built at ntsc renders",
          "[mesen][mesen-node][settings]") {
    // Upstream's NES has no NtscJapan timing (NesApu::Run would spin on a zero frame-counter step table): the core
    // runs a Famicom on NTSC timing, so the two builds are the same console, bit for bit, while the node keeps the
    // value it was given.
    MesenNesConfig cfg;
    cfg.romPath = RP_BLIPTOASTER_ROM_PATH;
    cfg.region = static_cast<std::uint32_t>(NesRegion::Ntsc);
    auto direct = std::make_unique<MesenNesSystem>(1, cfg, readFile(RP_BLIPTOASTER_ROM_PATH));
    direct->onActivate(kRate);
    auto rig = mesenRig();
    REQUIRE(rig.set(knobbed("rp.mesen.nes", rig.boot("rp.mesen.nes", 1, R"("region":"ntscJapan")"))).ok);
    auto* const core = dynamic_cast<MesenNesSystem*>(rig.builtCore(1));
    REQUIRE(core != nullptr);
    CHECK(core->config().region == static_cast<std::uint32_t>(NesRegion::NtscJapan));
    Direct d({direct.get()}, 2, {{0, 1}});
    CHECK(compare(rig, d, 3.0, afterBoot(*direct, *core)) == "");
    CHECK(sounds(d));
}

TEST_CASE("a Mesen node's build carries every knob of its type, checked field by field on the core it built",
          "[mesen][mesen-node][settings]") {
    // A field a type's config() forgets is seeded as applied and never reaches the core, which no twin at the defaults
    // catches: every knob here is away from its default, and each is read back off the built core.
    SECTION("NES") {
        // A card root this case alone names, in the `/` spelling a JSON string can hold (a Windows temp path is
        // backslashed). Two cores given one sdRoot share one emulated card, which is what the setting is for and not
        // what a knob check wants; the FIFO only stores the path it is given, so a case that names a root and runs no
        // block leaves nothing on disk.
        const std::string sdRoot =
            (std::filesystem::temp_directory_path() /
             ("rp-engine-graph-nes-sd-" + std::to_string(std::random_device{}()))).generic_string();
        auto rig = mesenRig();
        REQUIRE(rig.set(knobbed("rp.mesen.nes", rig.boot(
                                                    "rp.mesen.nes", 1,
                                                    R"("region":"dendy","removeSpriteLimit":true,"apuLatencyMs":2,)"
                                                    R"("s5bNoise":"chip","mmc5PhaseReset":"chip",)"
                                                    R"("sdRoot":")" + sdRoot + R"(","fifo":"hardware",)"
                                                    R"("fifoDepth":4096,"fifoBytesPerSecond":150000,"n8Link":"off",)"
                                                    R"("n8LinkRttUs":3000,"channelExportMode":"individualMono",)"
                                                    R"("video":"fast","triangle":"hold")")))
                    .ok);
        const auto* const core = dynamic_cast<const MesenNesSystem*>(rig.builtCore(1));
        REQUIRE(core != nullptr);
        const MesenNesConfig& cfg = core->config();
        CHECK(cfg.region == static_cast<std::uint32_t>(NesRegion::Dendy));
        CHECK(cfg.removeSpriteLimit);
        CHECK(cfg.apuLatencyMs == 2.0);
        CHECK(cfg.s5bNoise == static_cast<std::uint32_t>(CartridgeAccuracy::Chip));
        CHECK(cfg.mmc5PhaseReset == static_cast<std::uint32_t>(CartridgeAccuracy::Chip));
        CHECK(cfg.sdRoot == sdRoot);
        CHECK(cfg.fifo == 1);
        CHECK(cfg.fifoDepth == 4096);
        CHECK(cfg.fifoBytesPerSecond == 150000);
        CHECK(cfg.n8Link == 1u);  // "off"
        CHECK(cfg.n8LinkRttUs == 3000);
        CHECK(cfg.channelExportMode == 3);
        CHECK(cfg.video == static_cast<std::uint32_t>(NesVideo::Fast));
        CHECK(cfg.triangle == static_cast<std::uint32_t>(NesTriangle::Hold));
    }
    SECTION("Master System") {
        auto rig = mesenRig();
        REQUIRE(rig.set(knobbed("rp.mesen.sms", rig.boot("rp.mesen.sms", 1, R"("enableFm":false,"gameGear":true)"))).ok);
        const auto* const core = dynamic_cast<const MesenSmsSystem*>(rig.builtCore(1));
        REQUIRE(core != nullptr);
        CHECK_FALSE(core->config().enableFm);
        CHECK(core->config().gameGear);
    }
}

TEST_CASE("a document naming a construct-time field's fallback builds the core a document naming none builds",
          "[mesen][mesen-node][settings]") {
    // A fresh role config names every construct-time field at the value buildGraph.ts writes as its fallback
    // (CONSTRUCT_FIELDS), read here out of the TS the way the knob ranges are. A node builds its core at the
    // config's own default when a field is absent, so a document naming the fallbacks must build the same core: a
    // later native default the fallback does not follow would make a sparse stored config name another value than a
    // fresh one, and an old project would rebuild - losing its state - on its first edit.
    SECTION("NES") {
        auto rig = mesenRig();
        REQUIRE(rig.set(knobbed("rp.mesen.nes", rig.boot("rp.mesen.nes", 1))).ok);
        const auto* const absent = dynamic_cast<const MesenNesSystem*>(rig.builtCore(1));
        REQUIRE(absent != nullptr);
        const MesenNesConfig atDefaults = absent->config();
        // Every construct-time field, as the document buildGraph writes for a fresh config names it. The expected
        // list is the check, not the source: a field added to CONSTRUCT_FIELDS fails here until its core comparison
        // is added below.
        const auto fields = tsConstructFields("rp.mesen.nes");
        REQUIRE(constructJson(fields) ==
                R"("sdRoot":"","fifo":"instant","fifoDepth":0,"fifoBytesPerSecond":0,"n8Link":"auto",)"
                R"("n8LinkRttUs":2200,"channelExportMode":"mix")");
        REQUIRE(rig.set(knobbed("rp.mesen.nes", rig.boot("rp.mesen.nes", 2, constructJson(fields)))).ok);
        const auto* const core = dynamic_cast<const MesenNesSystem*>(rig.builtCore(2));
        REQUIRE(core != nullptr);
        const MesenNesConfig& cfg = core->config();
        CHECK(cfg.sdRoot == atDefaults.sdRoot);
        CHECK(cfg.fifo == atDefaults.fifo);
        CHECK(cfg.fifoDepth == atDefaults.fifoDepth);
        CHECK(cfg.fifoBytesPerSecond == atDefaults.fifoBytesPerSecond);
        CHECK(cfg.n8Link == atDefaults.n8Link);
        CHECK(cfg.n8LinkRttUs == atDefaults.n8LinkRttUs);
        CHECK(cfg.channelExportMode == atDefaults.channelExportMode);
    }
    SECTION("Master System") {
        auto rig = mesenRig();
        REQUIRE(rig.set(knobbed("rp.mesen.sms", rig.boot("rp.mesen.sms", 1))).ok);
        const auto* const absent = dynamic_cast<const MesenSmsSystem*>(rig.builtCore(1));
        REQUIRE(absent != nullptr);
        const MesenSmsConfig atDefaults = absent->config();
        const auto fields = tsConstructFields("rp.mesen.sms");
        REQUIRE(constructJson(fields) == R"("enableFm":true)");
        REQUIRE(rig.set(knobbed("rp.mesen.sms", rig.boot("rp.mesen.sms", 2, constructJson(fields)))).ok);
        const auto* const core = dynamic_cast<const MesenSmsSystem*>(rig.builtCore(2));
        REQUIRE(core != nullptr);
        CHECK(core->config().enableFm == atDefaults.enableFm);
    }
}

TEST_CASE("a knob absent from a NES node's settings leaves its core as it was built, or as the last document left it",
          "[mesen][mesen-node][settings]") {
    auto rig = mesenRig();
    // Built as Pal; a document that carries no region leaves it as it was built.
    REQUIRE(rig.set(knobbed("rp.mesen.nes", rig.boot(
                                                "rp.mesen.nes", 1,
                                                R"("region":"pal","removeSpriteLimit":true,"apuLatencyMs":3,)"
                                                R"("s5bNoise":"chip","mmc5PhaseReset":"chip")")))
                .ok);
    const auto* const core = dynamic_cast<const MesenNesSystem*>(rig.builtCore(1));
    REQUIRE(core != nullptr);
    REQUIRE(rig.set(knobbed("rp.mesen.nes", rig.boot("rp.mesen.nes", 1))).ok);
    run(rig, 512, 4);
    CHECK(core->config().region == static_cast<std::uint32_t>(NesRegion::Pal));
    CHECK(core->config().removeSpriteLimit);
    CHECK(core->config().apuLatencyMs == 3.0);
    CHECK(core->config().s5bNoise == 0);
    CHECK(core->config().mmc5PhaseReset == 0);
}

TEST_CASE("a NES node's settings allocate no more on the block thread than the same window with no edit",
          "[mesen][mesen-node][settings]") {
    // Mesen allocates inside its own blocks, so the claim is relative. A second core, warmed through the same blocks,
    // is the no-edit window at the same emulated time. The block an edit lands in is skipped: the changed emulation can
    // make Mesen allocate a little differently there (the setters themselves are held separately).
    auto rig = mesenRig();
    auto control = mesenRig();
    REQUIRE(rig.set(knobbed("rp.mesen.nes", rig.boot("rp.mesen.nes", 1))).ok);
    REQUIRE(control.set(knobbed("rp.mesen.nes", control.boot("rp.mesen.nes", 1))).ok);
    const auto* const core = dynamic_cast<const MesenNesSystem*>(rig.builtCore(1));
    REQUIRE(core != nullptr);
    Lanes out(2), controlOut(2);
    const rp_transport t{kRate, 120.0, 0.0, 0};
    for (int b = 0; b < 8; ++b) {
        rig.host->processBlock(512, t, out.ptrs.data(), 2);
        control.host->processBlock(512, t, controlOut.ptrs.data(), 2);
    }
    rig.host->setAudioThreadOwns(true);      // so the commit happens in a block, as it does under an audio thread
    control.host->setAudioThreadOwns(true);
    const auto window = [&](rp::testing::NodeRig& r, Lanes& lanes) {
        rp::test::beginCountingAllocations();
        for (int b = 0; b < 2; ++b) r.host->processBlock(512, t, lanes.ptrs.data(), 2);
        return rp::test::endCountingAllocations();
    };
    window(control, controlOut);  // the control's edit block, at the same emulated time
    const auto idle = window(control, controlOut);
    REQUIRE(rig.set(knobbed("rp.mesen.nes", rig.boot(
                                                "rp.mesen.nes", 1,
                                                R"("removeSpriteLimit":true,"apuLatencyMs":2,"s5bNoise":"chip",)"
                                                R"("mmc5PhaseReset":"chip")")))
                .ok);
    window(rig, out);  // the block the settings land in
    const auto knobs = window(rig, out);
    rig.host->setAudioThreadOwns(false);
    control.host->setAudioThreadOwns(false);
    INFO("idle " << idle.allocations << " allocations / " << idle.frees << " frees, knobs " << knobs.allocations
                 << " / " << knobs.frees);
    CHECK(knobs.allocations == idle.allocations);
    CHECK(knobs.frees == idle.frees);
    CHECK(core->config().removeSpriteLimit);
    CHECK(core->config().apuLatencyMs == 2.0);
    CHECK(core->config().s5bNoise == 0);
    CHECK(core->config().mmc5PhaseReset == 0);
}

TEST_CASE("a Mesen node gives its core the document's params before the core's first block, and each change at the "
          "start of the block it lands in",
          "[mesen][mesen-node][params]") {
    SECTION("NES, its expansion volume in whole percent") {
        auto rig = mesenRig();
        auto direct = nes(1, 0);
        REQUIRE(rig.set(knobbed("rp.mesen.nes", rig.boot("rp.mesen.nes", 1), R"("gain":-6,"expansionVolume":40)")).ok);
        auto* const core = dynamic_cast<MesenNesSystem*>(rig.builtCore(1));
        REQUIRE(core != nullptr);
        direct->setGainDb(-6.0f, true);  // the node snaps its first value in
        direct->setExpansionVolume(40);
        Direct d({direct.get()}, 2, {{0, 1}});
        auto edit = once(2.0, [&] {
            REQUIRE(rig.host->setParam("sys", "expansionVolume", 150.4));  // rounded, as an int param's value is
            REQUIRE(rig.host->setParam("sys", "gain", 3.0));
            direct->setExpansionVolume(150);
            direct->setGainDb(3.0f);
        });
        auto note = afterBoot(*direct, *core);
        CHECK(compare(rig, d, 3.0, [&](std::uint64_t at) { note(at); edit(at); }) == "");
        CHECK(core->config().gainDb == 3.0f);
        CHECK(core->config().expansionVolume == 150);
        CHECK(sounds(d));
    }
    SECTION("SMS") {
        auto rig = mesenRig();
        auto direct = sms(1);
        REQUIRE(rig.set(knobbed("rp.mesen.sms", smsNode(rig, 1), R"("gain":-9)")).ok);
        SystemBase* const graphCore = rig.builtCore(1);
        REQUIRE(graphCore != nullptr);
        direct->setGainDb(-9.0f, true);  // the node snaps its first value in
        Direct d({direct.get()}, 2, {{0, 1}});
        CHECK(compare(rig, d, 5.0, smsStart(*direct, *graphCore)) == "");
        CHECK(sounds(d));
    }
}

TEST_CASE("a NES node's param edit allocates no more on the block thread than the same window with no edit",
          "[mesen][mesen-node][params]") {
    auto rig = mesenRig();
    auto control = mesenRig();
    REQUIRE(rig.set(knobbed("rp.mesen.nes", rig.boot("rp.mesen.nes", 1))).ok);
    REQUIRE(control.set(knobbed("rp.mesen.nes", control.boot("rp.mesen.nes", 1))).ok);
    const auto* const core = dynamic_cast<const MesenNesSystem*>(rig.builtCore(1));
    REQUIRE(core != nullptr);
    Lanes out(2), controlOut(2);
    const rp_transport t{kRate, 120.0, 0.0, 0};
    for (int b = 0; b < 8; ++b) {
        rig.host->processBlock(512, t, out.ptrs.data(), 2);
        control.host->processBlock(512, t, controlOut.ptrs.data(), 2);
    }
    rig.host->setAudioThreadOwns(true);
    control.host->setAudioThreadOwns(true);
    const auto window = [&](rp::testing::NodeRig& r, Lanes& lanes) {
        rp::test::beginCountingAllocations();
        for (int b = 0; b < 2; ++b) r.host->processBlock(512, t, lanes.ptrs.data(), 2);
        return rp::test::endCountingAllocations();
    };
    window(control, controlOut);  // the control's edit block, at the same emulated time
    const auto idle = window(control, controlOut);
    REQUIRE(rig.host->setParam("sys", "gain", -6.0));
    REQUIRE(rig.host->setParam("sys", "expansionVolume", 40));
    window(rig, out);  // the block the params land in
    const auto live = window(rig, out);
    rig.host->setAudioThreadOwns(false);
    control.host->setAudioThreadOwns(false);
    INFO("idle " << idle.allocations << " allocations / " << idle.frees << " frees, live " << live.allocations << " / "
                 << live.frees);
    CHECK(live.allocations == idle.allocations);
    CHECK(live.frees == idle.frees);
    CHECK(core->config().gainDb == -6.0f);
    CHECK(core->config().expansionVolume == 40);
}

TEST_CASE("a wire's value reaches a NES node's params clamped to their ranges", "[mesen][mesen-node][params]") {
    const auto driven = [](bool infinite, double level) {
        auto rig = mesenRig();
        const std::string value = R"({"level":)" + rp::graph::jsNumber(level) +
                                  (infinite ? R"(,"infinite":true)" : "") + "}";
        const std::string doc = R"({"nodes":[{"id":"gain","type":"rp.test.level","settings":)" + value +
                                R"(},{"id":"exp","type":"rp.test.level","settings":)" + value +
                                R"(},{"id":"sys","type":"rp.mesen.nes","settings":{)" + rig.boot("rp.mesen.nes", 1) +
                                R"(}},{"id":"out","type":"rp.host.audio-out","settings":{"buses":[2]}}],)" +
                                R"("wires":[{"from":"gain.out","to":"sys.gain"},{"from":"exp.out","to":"sys.expansionVolume"},)" +
                                R"({"from":"sys.mix","to":"out.out.1-2"}]})";
        REQUIRE(rig.set(doc).ok);
        const auto* const core = dynamic_cast<const MesenNesSystem*>(rig.builtCore(1));
        REQUIRE(core != nullptr);
        Lanes out(2);
        const rp_transport t{kRate, 120.0, 0.0, 0};
        for (int b = 0; b < 3; ++b) rig.host->processBlock(256, t, out.ptrs.data(), 2);
        return std::pair{core->config().gainDb, core->config().expansionVolume};
    };
    // A wire carries any double: a value past the range lands at the range's end, and an infinity too.
    CHECK(driven(false, 1e9) == std::pair{12.0f, 200u});
    CHECK(driven(false, -1e9) == std::pair{-90.0f, 0u});
    CHECK(driven(true, 1.0) == std::pair{12.0f, 200u});
    CHECK(driven(true, -1.0) == std::pair{-90.0f, 0u});
}

TEST_CASE("a NES node built from its ROM resource restores a savestate seed, bit for bit",
          "[mesen][mesen-node][resources]") {
    // A savestate is a build seed, and a Mesen core's restore is a private virtual reached only through
    // seedSramAndState, so this pins the dispatch: the node's core and a directly built one restore the same bytes
    // and render the same block, the N8 flush a restore makes included. The seed is taken while the ROM is playing a
    // note, so a core that skips the restore starts silent and the comparison sees it. The ROM is in the repository,
    // so CI runs it.
    auto rig = mesenRig();
    auto source = nes(9, 0);
    Direct driver({source.get()}, 2, {{0, 1}});
    std::vector<std::uint8_t> state;
    for (int b = 0, at = 0; b < 400 && state.empty(); ++b, at += 512) {
        if (at < static_cast<int>(1.5 * kRate) && at + 512 >= static_cast<int>(1.5 * kRate)) noteOn(*source, 0, 60);
        driver.sounded = false;
        driver.block(512);
        if (driver.sounded) state = source->saveStateBytes();  // the note is sounding across the next boundary
    }
    REQUIRE(!state.empty());
    MesenNesConfig cfg;
    cfg.romPath = RP_BLIPTOASTER_ROM_PATH;
    cfg.savestate = state;
    auto direct = std::make_unique<MesenNesSystem>(1, cfg, readFile(RP_BLIPTOASTER_ROM_PATH));
    direct->onActivate(kRate);
    // The seed's first block carries signal, which is what makes a core that boots fresh instead of restoring audible.
    auto probe = std::make_unique<MesenNesSystem>(1, cfg, readFile(RP_BLIPTOASTER_ROM_PATH));
    probe->onActivate(kRate);
    Direct first({probe.get()}, 2, {{0, 1}});
    first.block(512);
    REQUIRE(sounds(first));
    const auto romId = resource(rig, "rom", readFile(RP_BLIPTOASTER_ROM_PATH));
    const auto stateId = resource(rig, "state", state);
    REQUIRE(rig.set(R"({"nodes":[{"id":"sys-1","type":"rp.mesen.nes","settings":{)" +
                    rig.boot("rp.mesen.nes", 1, R"("state":"res:)" + std::to_string(stateId) + "\"", romId) +
                    R"(}},{"id":"out","type":"rp.host.audio-out","settings":{"buses":[2]}}],
                        "wires":[{"from":"sys-1.mix","to":"out.out.1-2"}]})").ok);
    auto* const built = dynamic_cast<MesenNesSystem*>(rig.builtCore(1));
    REQUIRE(built != nullptr);
    CHECK(built->config().savestate == state);  // the seed reached the built core's config, not only its audio
    Direct d({direct.get()}, 2, {{0, 1}});
    CHECK(compare(rig, d, 1.0) == "");
    CHECK(sounds(d));
}

TEST_CASE("a NES node built from its ROM resource takes its region, export mode and expansion volume",
          "[mesen][mesen-node][resources]") {
    const auto rom = readFile(RP_BLIPTOASTER_ROM_PATH);
    auto rig = mesenRig();
    MesenNesConfig cfg;
    cfg.romPath = RP_BLIPTOASTER_ROM_PATH;
    cfg.region = static_cast<std::uint32_t>(NesRegion::Ntsc);
    cfg.channelExportMode = 1;  // stereoModPins: three mono streams
    cfg.expansionVolume = 50;   // a direct core built at the volume; the node gives its param at its first block
    auto direct = std::make_unique<MesenNesSystem>(1, cfg, rom);
    direct->onActivate(kRate);
    const auto romId = resource(rig, "rom", rom);
    REQUIRE(rig.set(R"({"nodes":[{"id":"sys-1","type":"rp.mesen.nes","settings":{)" +
                    rig.boot("rp.mesen.nes", 1,
                             R"("region":"ntsc","channelExportMode":"stereoModPins")", romId) +
                    R"(},"params":{"expansionVolume":50}},{"id":"out","type":"rp.host.audio-out",)"
                    R"("settings":{"buses":[1,1,1]}}],"wires":[{"from":"sys-1.pins.pulse","to":"out.out.1"},)"
                    R"({"from":"sys-1.pins.tnd","to":"out.out.2"},{"from":"sys-1.pins.expansion","to":"out.out.3"}]})")
                .ok);
    auto* built = rig.builtCore(1);
    REQUIRE(built != nullptr);
    CHECK(dynamic_cast<MesenNesSystem*>(built)->config().region == static_cast<std::uint32_t>(NesRegion::Ntsc));
    Direct d({direct.get()}, 3, {{0, 0, 1, 1, 2, 2}});  // a mono stream's two lanes are one buffer
    CHECK(compare(rig, d, 3.0, afterBoot(*direct, *built)) == "");
    CHECK(sounds(d));
}

TEST_CASE("a Master System node built from its ROM resource boots with FM off", "[mesen][mesen-node][resources]") {
    auto rig = mesenRig();
    auto direct = sms(1);
    const auto romId = resource(rig, "rom", readFile(RP_SMS_ROM_PATH));
    // smsggdj reads its options from the battery: the same image, and the same seed sms() builds the core with.
    std::vector<std::uint8_t> sram(32 * 1024, 0);
    const std::uint8_t header[] = {'S', 'M', 'D', 'J', '4', 1, 32}, options[] = {0x43, 0x46, 0, 0, 0, 0, 0};
    std::memcpy(sram.data(), header, sizeof header);
    std::memcpy(sram.data() + 0x3f60, options, sizeof options);
    const auto sramId = resource(rig, "sram", sram);
    REQUIRE(rig.set(R"({"nodes":[{"id":"sys-1","type":"rp.mesen.sms","settings":{)" +
                    rig.boot("rp.mesen.sms", 1, R"("sram":"res:)" + std::to_string(sramId) +
                             R"(","enableFm":false,"romName":"smsggdj_v0_45")", romId) +
                    R"(}},{"id":"out","type":"rp.host.audio-out","settings":{"buses":[2]}}],
                        "wires":[{"from":"sys-1.mix","to":"out.out.1-2"}]})").ok);
    auto* built = rig.builtCore(1);
    REQUIRE(built != nullptr);
    CHECK_FALSE(dynamic_cast<MesenSmsSystem*>(built)->config().enableFm);
    Direct d({direct.get()}, 2, {{0, 1}});
    CHECK(compare(rig, d, 5.0, smsStart(*direct, *built)) == "");
    CHECK(sounds(d));
}

TEST_CASE("a GBA node built from its ROM resource renders what a core built from the same bytes renders",
          "[mesen][mesen-node][resources]") {
    // The GBA is the one console whose typed path no other resource case reaches, and its ROM is a sibling fixture, so
    // the case SKIPs, counted, on a run without one (as CI's) rather than passing as if it had run.
    const auto rom = resourceFixture("/roms/nanoloop287d.gba");
    if (rom.empty()) SKIP("the GBA fixture ROM is absent from the resources tree");
    auto rig = mesenRig();
    auto direct = std::make_unique<MesenGbaSystem>(1, MesenGbaConfig{}, rom);
    direct->onActivate(kRate);
    const auto romId = resource(rig, "rom", rom);
    REQUIRE(rig.set(R"({"nodes":[{"id":"sys-1","type":"rp.mesen.gba","settings":{)" +
                    rig.boot("rp.mesen.gba", 1, "", romId) +
                    R"(}},{"id":"out","type":"rp.host.audio-out","settings":{"buses":[2]}}],
                        "wires":[{"from":"sys-1.mix","to":"out.out.1-2"}]})").ok);
    auto* built = rig.builtCore(1);
    REQUIRE(built != nullptr);
    CHECK(dynamic_cast<MesenGbaSystem*>(built) != nullptr);
    Direct d({direct.get()}, 2, {{0, 1}});
    // Nanoloop plays nothing until it is told to: both cores get the same Start.
    const auto start = [a = direct.get(), b = built, pressed = false](std::uint64_t at) mutable {
        if (pressed || at < static_cast<std::uint64_t>(1.0 * kRate)) return;
        for (SystemBase* s : {static_cast<SystemBase*>(a), b})
            s->pressButton(static_cast<std::uint8_t>(GbaButton::Start), true);
        pressed = true;
    };
    CHECK(compare(rig, d, 4.0, start) == "");
    CHECK(d.sounded);
}
