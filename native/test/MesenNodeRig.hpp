#pragma once

// The node rig and the documents the Mesen node cases share: a rig over the Mesen package alone with the fixtures each
// console boots, a document of one system node and its mix, and the error codes a refused document names.
//
// Moved from RetroPlug's SystemNode.test.cpp (part 3b-4).

#include <cstdint>
#include <string>
#include <vector>

#include "MesenTestRoms.hpp"
#include "graph/GraphHost.hpp"
#include "system/mesen/MesenNode.hpp"
#include "testing/NodeRig.hpp"

namespace mesentest {

// A rig over the Mesen package alone, its ROM table the fixtures each console boots.
inline rp::testing::NodeRig mesenRig() {
    return rp::testing::NodeRig(
        kRate, 8192, {rp_mesen_package()}, [](const std::string& type) -> std::vector<std::uint8_t> {
            if (type == "rp.mesen.nes") return readFile(RP_BLIPTOASTER_ROM_PATH);
            if (type == "rp.mesen.sms") return readFile(RP_SMS_ROM_PATH);
            if (type == "rp.mesen.gba") return syntheticGbaRom();
            return {};
        });
}

// A system node "sys" of `type`, its `settings` members (what rig.boot answers, the system and ROM included), its param
// values (JSON members, or none), its mix on a stereo host pair.
inline std::string knobbed(const char* type, const std::string& settings, const std::string& params = "") {
    return R"({"nodes":[{"id":"sys","type":")" + std::string(type) + R"(","settings":{)" + settings + "}" +
           (params.empty() ? "" : R"(,"params":{)" + params + "}") + "}," +
           R"({"id":"out","type":"rp.host.audio-out","settings":{"buses":[2]}}],)"
           R"("wires":[{"from":"sys.mix","to":"out.out.1-2"}]})";
}

inline std::string codes(const rp::graph::SetGraphResult& r) {
    std::string s;
    for (const auto& e : r.errors) s += (s.empty() ? "" : ",") + e.code;
    return s;
}

}  // namespace mesentest
