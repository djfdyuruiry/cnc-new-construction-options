// Standalone test for the Remaster binary -> SaveGame_v1 JSON converter.
// Walks the genuine Remaster DLL fixture end-to-end (DLL prologue ->
// header -> map/cells -> heaps -> layers -> score -> base -> misc,
// landing exactly on EOF) and checks section counts against an
// independent Python walk of the same file.
//
// Built with -DREMASTER_BUILD so legacy_converter.cpp selects the
// Remaster schema dataset and DLL-prologue handling.

#include <cassert>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "legacy-save-parser/legacy_converter.h"
#include "legacy-save-parser/legacy_schema_remaster.h"

namespace {

using namespace LegacySaveParser;

std::vector<std::byte> Read_Fixture(const char* path)
{
    std::ifstream stream(path, std::ios::binary);
    assert(stream.good());
    stream.seekg(0, std::ios::end);
    const std::streamoff size = stream.tellg();
    stream.seekg(0, std::ios::beg);
    std::vector<std::byte> data(static_cast<std::size_t>(size));
    stream.read(reinterpret_cast<char*>(data.data()), size);
    assert(stream.gcount() == size);
    return data;
}

nlohmann::json Template_Doc()
{
    nlohmann::json doc;
    doc["ScenarioState"] = nlohmann::json::object();
    doc["Objects"] = nlohmann::json::object();
    doc["GameCellTriggers"] = {{"_items", nlohmann::json::object()},
                               {"_vector_size", 0}, {"ActiveCount", 0}, {"GrowthStep", 0}};
    doc["GameHouseTriggers"] = nlohmann::json::array();
    for (int i = 0; i < 10; ++i) {
        doc["GameHouseTriggers"].push_back(
            {{"_items", nlohmann::json::object()}, {"_vector_size", 0}, {"ActiveCount", 0}, {"GrowthStep", 0}});
    }
    doc["RemovedTriggers"] = nlohmann::json::array();
    doc["GameMap"] = nlohmann::json::object();
    doc["GameLogic"] = nlohmann::json::array();
    doc["Layers"] = nlohmann::json::array();
    doc["AiBase"] = nlohmann::json::object();
    doc["GameScore"] = nlohmann::json::object();
    doc["Rules"] = nlohmann::json::object();
    return doc;
}

} // namespace

int main(int argc, char* argv[])
{
    const char* fixture_path = argc > 1 ? argv[1] : "tests/fixtures/remaster_savegame_nod13c.sav";
    const auto data = Read_Fixture(fixture_path);
    const auto& schema = Get_Remaster_Schema();
    assert(schema.savegame_version == 0x1002F8Cu);
    assert(schema.dll_api_version.has_value() && *schema.dll_api_version == 0x102u);

    LegacyHeaderInfo header;
    assert(Try_Read_Legacy_Header(data, header));
    assert(header.scenario == 13);
    assert(header.house_ordinal == 1); // HOUSE_BAD (NOD)
    assert(header.version == 0x1002F8Cu);

    std::size_t warnings = 0;
    const auto converted = Convert_To_Json(data, schema, Template_Doc(),
                                           [&warnings](const std::string&) { ++warnings; });

    const auto& doc = converted.doc;
    assert(converted.header.scenario == 13);
    assert(converted.theater == 0); // THEATER_DESERT

    // Heaps: counts from the independent Python walk of this fixture.
    const auto& objects = doc["Objects"];
    assert(objects["HousesHeap"].size() == 10);
    assert(objects["TeamTypesHeap"].size() == 18);
    assert(objects["TeamsHeap"].size() == 1);
    assert(objects["TriggersHeap"].size() == 24);
    assert(objects["AircraftHeap"].size() == 4);
    assert(objects["BuildingsHeap"].size() == 91);
    assert(objects["InfantryHeap"].size() == 27);
    assert(objects["TerrainsHeap"].size() == 36);
    assert(objects["UnitsHeap"].size() == 36);
    assert(objects["AnimsHeap"].empty());
    assert(objects["BulletsHeap"].empty());
    assert(objects["OverlaysHeap"].empty());
    assert(objects["SmudgesHeap"].empty());
    assert(objects["TemplatesHeap"].empty());
    assert(objects["FactoriesHeap"].empty());

    // Map: 2581 saved cells, Mouse block decoded.
    assert(doc["GameMap"]["Array"].size() == 2581);
    assert(doc["GameMap"]["Theater"].is_string());

    // Layers: Logic 194, Map layers 193 / 0 / 1.
    assert(doc["GameLogic"].size() == 194);
    assert(doc["Layers"].size() == 3);
    assert(doc["Layers"][0].size() == 193);
    assert(doc["Layers"][1].empty());
    assert(doc["Layers"][2].size() == 1);

    // AI base: 43 nodes.
    assert(doc["AiBase"]["Nodes"]["ActiveCount"] == 43);

    // Scenario state from misc values.
    assert(doc["ScenarioState"]["ScenarioNumber"] == 13);
    assert(doc["ScenarioState"]["FrameNumber"] == 97);
    assert(doc["ScenarioState"]["BriefMovieName"] == "NOD13");
    assert(doc["ScenarioState"]["Waypoints"].size() == 28);
    assert(doc["ScenarioState"]["Views"].size() == 4);

    std::cout << "legacy_converter_remaster_test: PASS (" << warnings << " warnings)" << std::endl;
    return 0;
}
