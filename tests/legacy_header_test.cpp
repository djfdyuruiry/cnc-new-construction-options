// Standalone test for the header-only legacy save read (the load-dialog
// path): LegacySaveParser::Read_Header against a genuine fixture, plus a
// wrong-flavour fixture that must be refused on SAVEGAME_VERSION mismatch.
// Compiled once per flavour (REMASTER_BUILD selects the schema dataset).

#include <cassert>
#include <iostream>
#include <string>

#include "legacy-save-parser/legacy_header.h"

using namespace LegacySaveParser;

int main(int argc, char* argv[])
{
#ifdef REMASTER_BUILD
    const char* good_fixture = argc > 1 ? argv[1] : "tests/fixtures/remaster_savegame_nod13c.sav";
    const char* wrong_flavour_fixture = argc > 2 ? argv[2] : "tests/fixtures/savegame.823";
#else
    const char* good_fixture = argc > 1 ? argv[1] : "tests/fixtures/savegame.823";
    const char* wrong_flavour_fixture = argc > 2 ? argv[2] : "tests/fixtures/remaster_savegame_nod13c.sav";
#endif

    // Build_Header directly: ordinal mapping with -1 (header-only) ordinals.
    const auto built = Build_Header(LegacyHeaderInfo{.Description = "x", .Scenario = 1, .HouseOrdinal = 0}, -1, -1);
    assert(built.Version == LEGACY_TARGET_VERSION);
    assert(built.ScenarioGameType == "NORMAL");
    assert(built.ScenarioID == 1);
    assert(built.ScenarioDirection == "NONE");
    assert(built.ScenarioVariation == "NONE");
    assert(built.PlayerHouseType == "GOODGUY");
    assert(built.PlayerActsLikeType == "GOODGUY");
    assert(built.PlayerType == "GDI");
    assert(built.Description == "x");

    const auto header = Read_Header(good_fixture);
    assert(header.has_value());
    assert(header->Version == LEGACY_TARGET_VERSION);
    assert(header->ScenarioID == 13);
    assert(header->ScenarioDirection == "NONE"); // -1: misc values not read
    assert(header->ScenarioVariation == "NONE");
    assert(header->PlayerHouseType == "BADGUY"); // HOUSE_BAD
    assert(header->PlayerActsLikeType == "BADGUY");
    assert(header->PlayerType == "NOD");
#ifdef REMASTER_BUILD
    // Remaster header description is "internal\r\n", trimmed at CR.
    assert(header->Description == "internal");
#else
    assert(header->Description == "Nod 13 EC");
#endif

    // Wrong flavour: header parses but the version does not match this
    // build's schema, so it must be refused.
    assert(!Read_Header(wrong_flavour_fixture).has_value());
    assert(!Read_Header("tests/fixtures/does-not-exist.sav").has_value());

    std::cout << "legacy_header_test: PASS" << std::endl;
    return 0;
}
