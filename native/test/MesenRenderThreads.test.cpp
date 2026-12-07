// A render gives the same bytes wherever it runs: on a worker thread that has already rendered other cores, and beside
// other renders on other threads. Mesen keeps process-wide and thread-local state (its global init, its scratch paths)
// that the renders after one meet; each render here builds its own core, plays two seconds of its ROM, and must equal
// the bytes the same render gives on the test's own thread.
//
// Moved from RetroPlug's EngineJobs.test.cpp (part 3b-4).

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "MesenTestRoms.hpp"
#include "system/SystemBase.hpp"
#include "graph/rp_node.h"  // rp_transport, which testing/SystemTwin.hpp uses without naming
#include "testing/SystemTwin.hpp"

using namespace mesentest;

namespace {

enum class Kind { Nes, Sms };

constexpr std::uint32_t kBlock  = 500;  // frames per block
constexpr int           kBlocks = 192;  // 2000 ms at 48 kHz, as the render rows were

// The core a row renders: built through its factory, so each render powers on a fresh one.
std::unique_ptr<SystemBase> build(Kind kind) {
    if (kind == Kind::Nes) return nes(1, 0);
    return sms(1);
}

// Two seconds of `kind`'s ROM, booted and left alone, as the stereo float lanes the core drains.
std::vector<float> render(Kind kind) {
    const auto         core = build(kind);
    std::vector<float> left(kBlock), right(kBlock);
    float*             lanes[2] = {left.data(), right.data()};
    std::vector<float> stream;
    for (int b = 0; b < kBlocks; ++b) {
        std::fill(left.begin(), left.end(), 0.0f);
        std::fill(right.begin(), right.end(), 0.0f);
        core->setBlockLanes(2);
        core->prepareForBlock(rp::testing::info(kBlock, kRate));
        while (core->stepIfBelowTarget(kBlock)) {
        }
        core->finishBlock(rp::testing::info(kBlock, kRate), lanes, 2);
        stream.insert(stream.end(), left.begin(), left.end());
        stream.insert(stream.end(), right.begin(), right.end());
    }
    return stream;
}

}  // namespace

TEST_CASE("renders run back to back on one reused thread and in parallel on several, each giving a direct run's bytes",
          "[mesen][render-threads]") {
    const std::vector<float> refNes = render(Kind::Nes);
    const std::vector<float> refSms = render(Kind::Sms);
    REQUIRE(refNes.size() == 2u * kBlock * kBlocks);
    REQUIRE(refSms.size() == refNes.size());
    const auto reference = [&](Kind k) -> const std::vector<float>& { return k == Kind::Nes ? refNes : refSms; };

    SECTION("back to back on one reused worker") {
        const std::vector<Kind>            queue = {Kind::Nes, Kind::Sms, Kind::Nes, Kind::Sms};
        std::vector<std::vector<float>>    got(queue.size());
        std::thread                        worker([&] {
            for (std::size_t i = 0; i < queue.size(); ++i) got[i] = render(queue[i]);
        });
        worker.join();
        for (std::size_t i = 0; i < queue.size(); ++i) {
            INFO("render " << i << (queue[i] == Kind::Nes ? " (nes)" : " (sms)"));
            CHECK(got[i] == reference(queue[i]));
        }
    }

    SECTION("in parallel on several threads, two of each") {
        const std::vector<Kind>         kinds = {Kind::Nes, Kind::Sms, Kind::Nes, Kind::Sms};
        std::vector<std::vector<float>> got(kinds.size());
        std::vector<std::thread>        threads;
        for (std::size_t i = 0; i < kinds.size(); ++i) threads.emplace_back([&, i] { got[i] = render(kinds[i]); });
        for (auto& t : threads) t.join();
        for (std::size_t i = 0; i < kinds.size(); ++i) {
            INFO("thread " << i << (kinds[i] == Kind::Nes ? " (nes)" : " (sms)"));
            CHECK(got[i] == reference(kinds[i]));
        }
    }
}
