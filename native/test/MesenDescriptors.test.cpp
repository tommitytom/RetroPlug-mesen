// What the Mesen nodes declare, held to what they build and to this package's TS:
//
//   * every rp.mesen.* type prepares statelessly, so setGraph never waits on a rebuild;
//   * a node's enum knobs take the labels the TS enums spell, its numbers the TS ranges, the SMS and the GBA carry the
//     fields every system node does and no knob of their own, and a value outside a range is refused with the
//     document (the settings oracle reads the TS sources the configure lists, ts/*.ts);
//   * every type's gain param holds the range the system node's constants spell, and the NES alone has the expansion
//     volume, in the range n8-wire's constants spell (the one knob that drives both the emulated chip and a real
//     cart's register);
//   * a NES's setters that do not reset allocate nothing, and its region reset does;
//   * a Master System with no romName stages its ROM under a stem of its own.
//
// Moved from RetroPlug's SystemNode.test.cpp and N8Node.test.cpp (part 3b-4). The gain range is read from
// system/SystemNode.hpp's kGainMinDb and kGainMaxDb where RetroPlug's case read the app's systemSettings.ts.

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "MesenBlockDrive.hpp"
#include "MesenTestRoms.hpp"
#include "graph/CanonicalJson.hpp"
#include "graph/CountingAllocator.hpp"
#include "graph/Descriptor.hpp"
#include "n8wire/ExpansionVolume.hpp"
#include "system/SystemBuild.hpp"
#include "system/SystemNode.hpp"
#include "system/mesen/MesenBackend.hpp"
#include "system/mesen/MesenNode.hpp"
#include "testing/NodeRig.hpp"
#include "testing/SettingsOracle.hpp"

using namespace mesentest;

namespace {

// A rig over the Mesen package alone, its ROM table the fixtures each console boots.
rp::testing::NodeRig mesenRig() {
    return rp::testing::NodeRig(
        kRate, 8192, {rp_mesen_package()}, [](const std::string& type) -> std::vector<std::uint8_t> {
            if (type == "rp.mesen.nes") return readFile(RP_BLIPTOASTER_ROM_PATH);
            if (type == "rp.mesen.sms") return readFile(RP_SMS_ROM_PATH);
            if (type == "rp.mesen.gba") return syntheticGbaRom();
            return {};
        });
}

// A system node "sys" of `type`, its `settings` members (what rig.boot answers, the system and ROM included), its mix
// on a stereo host pair.
std::string knobbed(const char* type, const std::string& settings) {
    return R"({"nodes":[{"id":"sys","type":")" + std::string(type) + R"(","settings":{)" + settings + "}}," +
           R"({"id":"out","type":"rp.host.audio-out","settings":{"buses":[2]}}],)"
           R"("wires":[{"from":"sys.mix","to":"out.out.1-2"}]})";
}

std::string codes(const rp::graph::SetGraphResult& r) {
    std::string s;
    for (const auto& e : r.errors) s += (s.empty() ? "" : ",") + e.code;
    return s;
}

// The TS settings oracle (testing/SettingsOracle.hpp, the SDK's) over the sources the configure lists (this package's
// ts/*.ts) and the package root their names resolve against.
const rp::testing::SettingsOracle& oracle() {
    static const rp::testing::SettingsOracle instance(RP_SETTINGS_TS_LIST, RP_SETTINGS_TS_ROOT);
    return instance;
}
std::vector<std::string> tsValues(const std::string& name) { return oracle().tsValues(name); }
std::vector<double> tsNumbers(const std::string& where, const std::string& entry) {
    return oracle().tsNumbers(where, entry);
}
std::vector<double> tsRange(const std::string& where, const std::string& entry) {
    return oracle().tsRange(where, entry);
}
std::string descriptorSource(const std::string& type) { return oracle().descriptorSource(type); }
using rp::testing::knobSchema;
using rp::testing::labelsOf;
using rp::testing::settingsSchema;

// Each param a registered type declares, as "<id> <type> <min>..<max> <default> <unit>".
std::vector<std::string> declaredParams(rp::testing::NodeRig& rig, const char* type) {
    const auto* const nodeType = rig.registry.find(type)->type;
    const auto descriptor = rp::graph::parseJson(nodeType->descriptor(nodeType));
    REQUIRE(descriptor);
    const auto params = descriptor->to_object()->get("params")->to_array();
    REQUIRE(params);
    std::vector<std::string> out;
    for (const auto& p : *params) {
        const auto o = *p.to_object();
        const auto num = [&](const char* key) { return rp::graph::jsNumber(*o.get(key)->to_double()); };
        out.push_back(*o.get("id")->to_string() + " " + *o.get("type")->to_string() + " " + num("min") + ".." +
                      num("max") + " " + num("default") + " " + *o.get("unit")->to_string());
    }
    return out;
}

}  // namespace

TEST_CASE("every Mesen node prepares statelessly, so setGraph never waits on a rebuild", "[mesen][settings]") {
    auto rig = mesenRig();
    for (const char* type : {"rp.mesen.nes", "rp.mesen.gba", "rp.mesen.sms"}) {
        INFO(type);
        CHECK(rig.registry.find(type)->type->flags == RP_TYPE_STATELESS_PREPARE);
    }
}

TEST_CASE("a Mesen node's enum knobs take the labels the TS enums spell, and its numbers their ranges",
          "[mesen][settings]") {
    auto rig = mesenRig();
    const auto nesSchema = settingsSchema(rig, "rp.mesen.nes");
    CHECK(labelsOf(knobSchema(nesSchema, "region")) == tsValues("REGION_VALUES"));
    CHECK(labelsOf(knobSchema(nesSchema, "s5bNoise")) == tsValues("CARTRIDGE_ACCURACY_VALUES"));
    CHECK(labelsOf(knobSchema(nesSchema, "mmc5PhaseReset")) == tsValues("CARTRIDGE_ACCURACY_VALUES"));
    CHECK(*knobSchema(nesSchema, "removeSpriteLimit").get("type")->to_string() == "boolean");
    CHECK(tsValues("REGION_VALUES").size() == 5);  // the reader found them
    // A range's bounds, each its own allOf branch. (The numbers a role schema clamps are read from the console package
    // whose role declares the field.)
    const auto bounds = [](const rfl::Generic::Object& knob) {
        std::vector<double> b;
        const auto branches = knob.get("allOf")->to_array();
        REQUIRE(branches);
        for (const auto& branch : *branches)
            for (const char* key : {"minimum", "maximum"})
                if (const auto v = branch.to_object()->get(key)) b.push_back(*v->to_double());
        return b;
    };
    // Each range is TS's, in all three copies: the console descriptor's setting field, which picks a value for the
    // document, the role schema's clamped field, which a stored or edited config comes through, and the node's own
    // declaration.
    CHECK(bounds(knobSchema(nesSchema, "apuLatencyMs")) == tsRange(descriptorSource("rp.mesen.nes"), "apuLatencyMs:"));
    CHECK(bounds(knobSchema(nesSchema, "apuLatencyMs")) == tsRange("ts/app.ts", "apuLatencyMs:"));
    CHECK(bounds(knobSchema(nesSchema, "apuLatencyMs")) == std::vector<double>{0.25, 6.0});
    // The NES's one param whose value comes from its core config, whole percent, the same range its role schema clamps.
    const auto roleRange = tsNumbers("ts/app.ts", "expansionVolume:");
    REQUIRE(roleRange.size() == 3);
    const auto nesType = rig.registry.find("rp.mesen.nes")->type;
    const auto descriptor = rp::graph::parseJson(nesType->descriptor(nesType));
    REQUIRE(descriptor);
    const auto params = descriptor->to_object()->get("params")->to_array();
    REQUIRE(params);
    bool found = false;
    for (const auto& p : *params) {
        const auto o = *p.to_object();
        const auto id = o.get("id");
        REQUIRE(id);
        if (*id->to_string() != "expansionVolume") continue;
        found = true;
        CHECK(*o.get("min")->to_double() == roleRange[0]);
        CHECK(*o.get("max")->to_double() == roleRange[1]);
    }
    REQUIRE(found);
    // Every type's gain param holds the range the system node's constants spell, the one a saved gain is clamped to
    // (RetroPlug's systemSettings.ts GAIN_MIN / GAIN_MAX, which its own case holds to the same constants).
    const std::vector<double> gainRange = {rp::host::kGainMinDb, rp::host::kGainMaxDb};
    REQUIRE(gainRange == std::vector<double>{-90.0, 12.0});
    for (const char* type : {"rp.mesen.nes", "rp.mesen.gba", "rp.mesen.sms"}) {
        INFO(type);
        const auto typeDesc =
            rp::graph::parseJson(rig.registry.find(type)->type->descriptor(rig.registry.find(type)->type));
        REQUIRE(typeDesc);
        const auto typeParams = typeDesc->to_object()->get("params")->to_array();
        REQUIRE(typeParams);
        bool gain = false;
        for (const auto& p : *typeParams) {
            const auto o = *p.to_object();
            const auto id = o.get("id");
            REQUIRE(id);
            if (*id->to_string() != "gain") continue;
            gain = true;
            CHECK(*o.get("min")->to_double() == gainRange[0]);
            CHECK(*o.get("max")->to_double() == gainRange[1]);
        }
        REQUIRE(gain);
    }
    // The GBA and the SMS carry the fields every system node does (the system it names, its ROM, its two seeds and the
    // ROM's name) and no knob of their own; the SMS adds its two construct-time fields (the machine and the FM unit).
    const std::pair<const char*, std::size_t> shared[] = {{"rp.mesen.gba", 5}, {"rp.mesen.sms", 7}};
    for (const auto& [type, fields] : shared) {
        INFO(type);
        CHECK(settingsSchema(rig, type).get("properties")->to_object()->size() == fields);
    }

    // Anything else is refused with the document: another spelling, a number out of its range. Each refused document
    // names a system of its own, so no field is spelt twice.
    for (const char* refused :
         {R"("apuLatencyMs":0.2)", R"("apuLatencyMs":7)", R"("region":"PAL")", R"("s5bNoise":1)"}) {
        INFO(refused);
        CHECK(codes(rig.set(knobbed("rp.mesen.nes", rig.boot("rp.mesen.nes", 2, refused)))) == "settings-invalid");
    }
}

TEST_CASE("every Mesen node takes its gain as a param, and a NES its expansion volume", "[mesen][params]") {
    auto rig = mesenRig();
    for (const char* type : {"rp.mesen.gba", "rp.mesen.sms"}) {
        INFO(type);
        CHECK(declaredParams(rig, type) == std::vector<std::string>{"gain float -90..12 0 dB"});
    }
    CHECK(declaredParams(rig, "rp.mesen.nes") ==
          std::vector<std::string>{"gain float -90..12 0 dB", "expansionVolume int 0..200 100 %"});
}

TEST_CASE("rp.mesen.nes's expansion-volume range is n8-wire's, since one knob drives the chip and the cart",
          "[mesen][n8-wire]") {
    // buildGraph hands rp.mesen.nes and rp.n8.nes the system's one knob, so a range that drifted on one side would
    // clamp the same value two ways. Both types read their param from n8wire/ExpansionVolume.hpp's constants, and this
    // holds the descriptor a document is planned against to them: the guard against a second copy of the range.
    // RetroPlug's N8Node.test.cpp holds the cart's half to the same constants.
    const rp_node_type* nes = nullptr;
    const rp_package*   package = rp_mesen_package();
    for (std::uint32_t t = 0; t < package->node_type_count; ++t)
        if (std::string(package->node_types[t]->id) == "rp.mesen.nes") nes = package->node_types[t];
    REQUIRE(nes != nullptr);
    const auto descriptor = rp::graph::parseDescriptor(nes->descriptor(nes));
    REQUIRE(descriptor);
    const rp::graph::ParamDesc* volume = rp::graph::findParam(descriptor->layout, "expansionVolume");
    REQUIRE(volume != nullptr);
    CHECK(volume->min == rp::n8::kExpansionVolumeMin);
    CHECK(volume->max == rp::n8::kExpansionVolumeMax);
    CHECK(volume->def == rp::n8::kExpansionVolumeDefault);
}

TEST_CASE("a NES's setters that do not reset allocate nothing, and its region reset does", "[mesen][settings]") {
    auto core = nes(1, 0);
    const auto count = [&](auto fn) {
        rp::test::beginCountingAllocations();
        fn();
        return rp::test::endCountingAllocations();
    };
    const auto remove = count([&] { core->setRemoveSpriteLimit(true); });
    const auto latency = count([&] { core->setApuLatencyMs(2.0); });
    const auto s5b = count([&] { core->setS5bNoise(0); });
    const auto mmc5 = count([&] { core->setMmc5PhaseReset(0); });
    const auto gain = count([&] { core->setGainDb(-6.0f); });
    const auto volume = count([&] { core->setExpansionVolume(40); });
    const auto region = count([&] { core->setRegion(static_cast<std::uint32_t>(NesRegion::Dendy)); });
    INFO("remove " << remove.allocations << ", latency " << latency.allocations << ", s5b " << s5b.allocations
                   << ", mmc5 " << mmc5.allocations << ", gain " << gain.allocations << ", volume "
                   << volume.allocations << ", region " << region.allocations);
    CHECK(remove.allocations == 0);
    CHECK(latency.allocations == 0);
    CHECK(s5b.allocations == 0);
    CHECK(mmc5.allocations == 0);
    CHECK(gain.allocations == 0);
    CHECK(volume.allocations == 0);
    CHECK(region.allocations > 0);  // UpdateRegion + Reset
    CHECK(core->config().region == static_cast<std::uint32_t>(NesRegion::Dendy));
}

TEST_CASE("a Master System node without a romName stages each system under a stem of its own",
          "[mesen][resources]") {
    // Mesen reads the battery's stem out of the staged file's name, so two systems staged under one fallback name share
    // one battery. A core built with no romName gets its system id in the stem; one built with a romName stages under
    // that instead. Both are built through the package's build function, as a node's build makes them.
    const auto rom = readFile(RP_SMS_ROM_PATH);
    MesenSmsConfig config;
    config.enableFm = false;
    const auto build = [&](SystemId id, std::string_view romName) {
        SystemBuildRequest request;
        request.rom = rom;
        request.romName = romName;
        request.build = rp::mesen::buildSmsCore;
        request.config = &config;
        rp_error err{};
        auto core = request.build(id, request, kRate, &err);
        REQUIRE(core != nullptr);
        return core;
    };
    auto unnamedCore = build(1, "");
    auto namedCore = build(2, "smsggdj_v0_45");
    auto* unnamed = dynamic_cast<MesenSmsSystem*>(unnamedCore.get());
    auto* named = dynamic_cast<MesenSmsSystem*>(namedCore.get());
    REQUIRE(unnamed != nullptr);
    REQUIRE(named != nullptr);
    const std::filesystem::path staged(unnamed->stagedRomPath()), explicitName(named->stagedRomPath());
    CHECK(staged.stem().string() == "system-1");
    CHECK(explicitName.stem().string() == "smsggdj_v0_45");
    CHECK(staged != explicitName);
}
