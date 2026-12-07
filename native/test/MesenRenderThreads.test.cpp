// A render gives the same bytes wherever it runs: beside other renders on other threads, and on a worker thread that
// has already rendered other cores. Mesen keeps process-wide and thread-local state (its global init, its scratch
// paths) that the renders after one meet; each render here builds its own core, plays two seconds of its ROM, and must
// equal the render the same ROM gives on the test's own thread.
//
// What a render holds is the audio it drained and a hash of the core's work RAM. The NES is sent a note once it has
// booted, so its audio sounds; the SMS makes no sound within two seconds unprompted, so its RAM hash is what shows the
// console ran. The parallel round runs first, so with the tag run alone its renders are the process's first Mesen
// cores, side by side: the one-time global init meets concurrent renders.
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
#include "graph/rp_node.h"  // rp_transport, which testing/SystemTwin.hpp uses without naming (the pinned SDK predates
                            // the fix that makes the header self-contained)
#include "testing/SystemTwin.hpp"

using namespace mesentest;

namespace {

enum class Kind { Nes, Sms };

constexpr std::uint32_t kBlock    = 500;  // frames per block
constexpr int           kBlocks   = 192;  // 2000 ms at 48 kHz, as the render rows were
constexpr int           kNoteAt   = 100;  // ~1 s: after BlipToaster boots, which drops a note sent before

struct Rendered {
    std::vector<float> stream;
    std::uint64_t      ram = 0;  // FNV-1a over the work RAM at the end; 0 when the core exposes none

    bool operator==(const Rendered& o) const { return stream == o.stream && ram == o.ram; }
};

// The core a row renders: built through its factory, so each render powers on a fresh one.
std::unique_ptr<SystemBase> build(Kind kind) {
    if (kind == Kind::Nes) return nes(1, 0);
    return sms(1);
}

// A hash of the work RAM. No assertion here: a render runs on threads Catch's assertions are not safe from.
std::uint64_t ramHashOf(SystemBase& core) {
    auto ram = core.getMemory(rp::MemoryType::Ram, rp::AccessType::Read);
    if (!ram.valid()) return 0;
    std::uint64_t hash = 1469598103934665603ull;
    for (std::size_t i = 0; i < ram.size(); ++i) {
        hash ^= ram[i];
        hash *= 1099511628211ull;
    }
    return hash;
}

// Two seconds of `kind`'s ROM as the stereo float lanes the core drains (the NES with one note), and its RAM hash.
Rendered render(Kind kind) {
    const auto         core = build(kind);
    std::vector<float> left(kBlock), right(kBlock);
    float*             lanes[2] = {left.data(), right.data()};
    Rendered           out;
    for (int b = 0; b < kBlocks; ++b) {
        if (kind == Kind::Nes && b == kNoteAt) noteOn(*core, 0, 60);
        std::fill(left.begin(), left.end(), 0.0f);
        std::fill(right.begin(), right.end(), 0.0f);
        core->setBlockLanes(2);
        core->prepareForBlock(rp::testing::info(kBlock, kRate));
        while (core->stepIfBelowTarget(kBlock)) {
        }
        core->finishBlock(rp::testing::info(kBlock, kRate), lanes, 2);
        out.stream.insert(out.stream.end(), left.begin(), left.end());
        out.stream.insert(out.stream.end(), right.begin(), right.end());
    }
    out.ram = ramHashOf(*core);
    return out;
}

// What each console renders on the test's own thread, and the checks that make the comparison mean something.
struct References {
    Rendered nes = render(Kind::Nes);
    Rendered sms = render(Kind::Sms);

    References() {
        REQUIRE(nes.stream.size() == 2u * kBlock * kBlocks);
        REQUIRE(sms.stream.size() == nes.stream.size());
        // Not silence: a NES silent on every thread compares equal, which is the vacuous case.
        CHECK(std::any_of(nes.stream.begin(), nes.stream.end(), [](float v) { return v != 0.0f; }));
        CHECK(nes.ram != 0);
        CHECK(sms.ram != 0);  // the SMS's proof that the console ran
    }
    const Rendered& of(Kind k) const { return k == Kind::Nes ? nes : sms; }
};

const char* name(Kind k) { return k == Kind::Nes ? " (nes)" : " (sms)"; }

}  // namespace

TEST_CASE("renders run back to back on one reused thread and in parallel on several, each giving a direct run's bytes",
          "[mesen][render-threads]") {
    const std::vector<Kind> kinds = {Kind::Nes, Kind::Sms, Kind::Nes, Kind::Sms};

    SECTION("in parallel on several threads, two of each") {
        std::vector<Rendered>    got(kinds.size());
        std::vector<std::thread> threads;
        for (std::size_t i = 0; i < kinds.size(); ++i) threads.emplace_back([&, i] { got[i] = render(kinds[i]); });
        for (auto& t : threads) t.join();
        const References ref;  // after the join: the parallel renders are the first cores this process builds
        for (std::size_t i = 0; i < kinds.size(); ++i) {
            INFO("thread " << i << name(kinds[i]));
            CHECK(got[i] == ref.of(kinds[i]));
        }
    }

    SECTION("back to back on one reused worker") {
        std::vector<Rendered> got(kinds.size());
        std::thread           worker([&] {
            for (std::size_t i = 0; i < kinds.size(); ++i) got[i] = render(kinds[i]);
        });
        worker.join();
        const References ref;
        for (std::size_t i = 0; i < kinds.size(); ++i) {
            INFO("render " << i << name(kinds[i]));
            CHECK(got[i] == ref.of(kinds[i]));
        }
    }
}
