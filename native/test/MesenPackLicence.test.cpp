// The Mesen pack's licence: the pack built from the Mesen package (retroplug_pack(mesen)) stages its LICENSE beside its
// manifest, and that file holds the GPL text Mesen is distributed under. The pack folder is a define naming the staged
// pack (RP_MESEN_PACK_DIR), which retroplug-mesen-test depends on retroplug-mesen-pack to build, in both builds.
//
// Moved from RetroPlug's MesenPack.test.cpp (part 3b-4).

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <filesystem>
#include <fstream>
#include <string>

TEST_CASE("the Mesen pack carries its licence", "[mesen][pack]") {
    std::ifstream in(std::filesystem::path(RP_MESEN_PACK_DIR) / "LICENSE");
    REQUIRE(in.good());
    std::string first;
    std::getline(in, first);
    CHECK_THAT(first, Catch::Matchers::ContainsSubstring("GNU GENERAL PUBLIC LICENSE"));
}
