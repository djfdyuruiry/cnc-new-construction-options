// Standalone test for the TD95 binary -> SaveGame_v1 JSON converter
// against a retail (unpatched) Windows 95 save, tests/fixtures/savegame.000
// (SCG01EA, scenario 1, GDI). Unlike the patched-version fixture
// (savegame.823), this one has non-empty Anims and Bullets heaps, and
// its BulletClass blocks are 60 bytes (the patched source's trailing
// IsLocked bitfield group does not exist in shipped binaries): the
// converter must default that field, not read past the block.

#include <cassert>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "legacy-save-parser/legacy_converter.h"
#include "legacy-save-parser/legacy_schema_td95.h"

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
    const char* fixture_path = argc > 1 ? argv[1] : "tests/fixtures/savegame.000";
    const auto data = Read_Fixture(fixture_path);
    const auto& schema = Get_Td95_Schema();
    assert(schema.savegame_version == 0x1001897u);

    LegacyHeaderInfo header;
    assert(Try_Read_Legacy_Header(data, header));
    assert(header.scenario == 1);
    assert(header.house_ordinal == 0); // HOUSE_GOOD (GDI)
    assert(header.version == 0x1001897u);

    std::size_t warnings = 0;
    const auto converted = Convert_To_Json(data, schema, Template_Doc(),
                                           [&warnings](const std::string&) { ++warnings; });

    const auto& doc = converted.doc;
    assert(converted.header.scenario == 1);
    assert(converted.theater == 2); // THEATER_TEMPERATE

    // Heaps: counts from an independent byte walk of this fixture.
    const auto& objects = doc["Objects"];
    assert(objects["HousesHeap"].size() == 10);
    assert(objects["TeamTypesHeap"].size() == 4);
    assert(objects["TeamsHeap"].size() == 1);
    assert(objects["TriggersHeap"].size() == 7);
    assert(objects["AnimsHeap"].size() == 9);
    assert(objects["BuildingsHeap"].size() == 3);
    assert(objects["BulletsHeap"].size() == 1); // 60-byte retail blocks
    assert(objects["InfantryHeap"].size() == 14);
    assert(objects["TerrainsHeap"].size() == 41);
    assert(objects["UnitsHeap"].size() == 2);
    assert(objects["AircraftHeap"].empty());
    assert(objects["FactoriesHeap"].empty());

    // Map: 937 saved cells.
    assert(doc["GameMap"]["Array"].size() == 937);
    assert(doc["GameMap"]["Theater"].is_string());

    // Layers: Logic 70, Map layers 61 / 8 / 1.
    assert(doc["GameLogic"].size() == 70);
    assert(doc["Layers"].size() == 3);
    assert(doc["Layers"][0].size() == 61);
    assert(doc["Layers"][1].size() == 8);
    assert(doc["Layers"][2].size() == 1);

    // Scenario state from misc values.
    assert(doc["ScenarioState"]["ScenarioNumber"] == 1);
    assert(doc["ScenarioState"]["FrameNumber"] == 29);
    assert(doc["ScenarioState"]["Waypoints"].size() == 28);
    assert(doc["ScenarioState"]["Views"].size() == 4);

    std::cout << "legacy_converter_retail_test: PASS (" << warnings << " warnings)" << std::endl;
    return 0;
}
