#include <functional>
#include <fstream>
#include <ranges>
#include <vector>

#include "function.h"
#include "savegame_v1.h"
#include "savegameresolver.h"

#include "legacy-save-parser/legacy_converter.h"
#ifdef REMASTER_BUILD
#include "legacy-save-parser/legacy_schema_remaster.h"
#else
#include "legacy-save-parser/legacy_schema_td95.h"
#endif

//The implementation of the current save game version
#define CURRENT_SAVE_CLASS SaveGame_v1
#define CURRENT_SAVE_CLASS_NAME NAMEOF(SaveGame_v1)

const std::string_view& SaveGameResolver::Current_Save_Version = CURRENT_SAVE_CLASS::Version_Name;
const std::vector<std::string_view> SaveGameResolver::Supported_Save_Versions = std::vector {
    CURRENT_SAVE_CLASS::Version_Name
};

// TODO: Write converter that parses remastered/original game binary save format, and emits a JSON file
bool SaveGameResolver::Save(CDFileClass& file, const char* description)
{
    std::string error_message;

    try {
        // build header
        SaveGameHeader header;

        header.Version = Current_Save_Version;
        header.Description = description;
        header.Read_Globals();
#ifndef REMASTER_BUILD
        header.Read_Screenshot_If_Present();
#else
        header.ScreenshotBase64.clear();
#endif

        // build save
        CURRENT_SAVE_CLASS save;

        save.Read_Globals();

        return save.To_File(file, header);
    } catch (const CncJsonException& e) {
        error_message = e.what();
    } catch (const nlohmann::json::exception& e) {
        error_message = e.what();
    } catch (const std::invalid_argument& e) {
        error_message = e.what();
    }

    CNC_LOG_ERROR("Error reading game state into {} instance: {}", CURRENT_SAVE_CLASS_NAME, error_message);
    return false;
}

namespace {

// Serialize a NoInit-constructed object placed in a real heap slot: a
// key-complete default template whose As_Target()/ID() calls (used by
// several TO_JSON implementations) see a valid heap member instead of
// fatalling off-heap. The slot is re-constructed by heap from_json later.
// With `zero` set, the slot is zeroed first (safe for classes whose
// TO_JSON touches no virtuals/pointers); without it the vtable stays
// intact for chains that call virtuals.
template<typename T, typename Heap>
nlohmann::json Heap_Slot_Default_Object(Heap& heap, bool zero)
{
    if (heap.Length() <= 0) {
        return nlohmann::json();
    }
    T* slot = heap.Raw_Ptr(0);
    if (slot == nullptr) {
        return nlohmann::json();
    }
    new (slot) T{NoInitClass()};
    if (zero) {
        std::memset(slot, 0, sizeof(T));
    }
    return nlohmann::json(*slot);
}

// Hydrate globals from an already-parsed header + save, reusing the JSON path.
std::optional<SaveGameHeader> Hydrate(const SaveGameHeader& header, const SaveGame_v1& save)
{
    std::string error_message;

    try {
        if (header.Write_Globals() && save.Write_Globals()) {
            SaveGameHeader hydrated = header;
            hydrated.Set_SaveGameData(std::move(save.Export_SaveGameData()));

            const auto screenshot_path = hydrated.Write_Screenshot_If_Present();

            if (screenshot_path.has_value()) {
                CNC_LOG_WARN("Screenshot: {}", *screenshot_path);
            }

            return hydrated;
        }
    } catch (const CncJsonException& e) {
        error_message = e.what();
    } catch (const nlohmann::json::exception& e) {
        error_message = e.what();
    } catch (const std::invalid_argument& e) {
        error_message = e.what();
    }

    CNC_LOG_ERROR("Save game is corrupt, JSON parse error: {}", error_message);
    return std::nullopt;
}

std::optional<std::string> Resolve_Full_Path(const std::string& path)
{
    CDFileClass file(path.c_str());
    if (!file.Is_Available() || !file.Open(READ)) {
        CNC_LOG_ERROR("Failed to open save game file: {}", path);
        file.Close();
        return std::nullopt;
    }
    std::string full_path = file.File_Name();
    file.Close();
    return full_path;
}

bool Read_All_Bytes(const std::string& full_path, std::vector<std::byte>& out)
{
    std::ifstream stream(full_path, std::ios::binary | std::ios::ate);
    if (!stream.good()) {
        return false;
    }
    const auto size = stream.tellg();
    stream.seekg(0, std::ios::beg);
    out.assign(static_cast<std::size_t>(size), std::byte{0});
    stream.read(reinterpret_cast<char*>(out.data()), size);
    return stream.gcount() == size;
}

std::optional<char> First_Non_Whitespace_Byte(const std::string& full_path)
{
    std::ifstream stream(full_path, std::ios::binary);
    if (!stream.good()) {
        return std::nullopt;
    }
    char byte = 0;
    while (stream.get(byte)) {
        if (byte != ' ' && byte != '\t' && byte != '\r' && byte != '\n') {
            return byte;
        }
    }
    return std::nullopt;
}

// Map a 1-byte HousesType ordinal to the string form TdTypeConverter expects.
std::string House_Ordinal_To_String(int32_t ordinal)
{
    switch (ordinal) {
    case -1: return "NONE";
    case 0: return "GOODGUY"; // HousesPatchTable alias for HOUSE_GOOD
    case 1: return "BADGUY";  // HousesPatchTable alias for HOUSE_BAD
    case 2: return "NEUTRAL";
    case 3: return "JP";
    case 4: return "MULTI1";
    case 5: return "MULTI2";
    case 6: return "MULTI3";
    case 7: return "MULTI4";
    case 8: return "MULTI5";
    case 9: return "MULTI6";
    default: return "";
    }
}

std::string Scen_Dir_To_String(int32_t ordinal)
{
    switch (ordinal) {
    case -1: return "NONE";
    case 0: return "EAST";
    case 1: return "WEST";
    default: return "";
    }
}

std::string Scen_Var_To_String(int32_t ordinal)
{
    switch (ordinal) {
    case -1: return "NONE";
    case 0: return "A";
    case 1: return "B";
    case 2: return "C";
    case 3: return "D";
    case 5: return "LOSE";
    default: return "";
    }
}

// Build a v1 header for a legacy binary save. Deliberately does NOT use
// SaveGameHeader::Read_Globals(): that dereferences PlayerPtr, which may be
// null after Clear_Scenario(). Every field is given a valid default instead.
SaveGameHeader Build_Legacy_Header(const LegacySaveParser::ConvertedDocument& converted)
{
    SaveGameHeader header;
    header.Version = SaveGame_v1::Version_Name;
    header.ScenarioGameType = "NORMAL";
    header.ScenarioID = static_cast<int>(converted.header.scenario);
    header.ScenarioDirection = Scen_Dir_To_String(converted.scen_dir);
    if (header.ScenarioDirection.empty()) {
        header.ScenarioDirection = "NONE";
    }
    header.ScenarioVariation = Scen_Var_To_String(converted.scen_var);
    if (header.ScenarioVariation.empty()) {
        header.ScenarioVariation = "NONE";
    }
    header.ScenarioName = std::nullopt;
    const auto house = House_Ordinal_To_String(converted.header.house_ordinal);
    header.PlayerHouseType = house.empty() ? "GOODGUY" : house;
    header.PlayerActsLikeType = header.PlayerHouseType;
    header.PlayerType = converted.header.house_ordinal == 1 ? "NOD"
                        : converted.header.house_ordinal == 3 ? "JP"
                        : converted.header.house_ordinal >= 4 ? "MPLAYER" : "GDI";
    header.Description = converted.header.description;
    header.ScreenshotBase64.clear();
    return header;
}

std::optional<SaveGameHeader> Load_Legacy(const std::string& path)
{
    const auto full_path = Resolve_Full_Path(path);
    if (!full_path.has_value()) {
        return std::nullopt;
    }
    std::vector<std::byte> data;
    if (!Read_All_Bytes(*full_path, data)) {
        CNC_LOG_ERROR("Failed to read legacy save game file: {}", path);
        return std::nullopt;
    }

#ifdef REMASTER_BUILD
    const auto& schema = LegacySaveParser::Get_Remaster_Schema();
    const char* flavor_name = "Remaster";
#else
    const auto& schema = LegacySaveParser::Get_Td95_Schema();
    const char* flavor_name = "TD95";
#endif
    LegacySaveParser::LegacyHeaderInfo header_info;
    if (!LegacySaveParser::Try_Read_Legacy_Header(data, header_info) ||
        header_info.version != schema.savegame_version) {
        CNC_LOG_ERROR("Legacy save game version mismatch (file 0x{:X}, expected 0x{:X}); refusing "
                         "to load (this build only accepts {} saves)",
                         header_info.version, schema.savegame_version, flavor_name);
        return std::nullopt;
    }

    // Template document: current live globals give every required key a
    // valid default; the converter overlays decoded legacy values on it.
    SaveGame_v1 template_save;
    template_save.Read_Globals();
    const nlohmann::json template_doc = template_save;

    std::size_t warning_count = 0;
    auto converted = LegacySaveParser::Convert_To_Json(
        data, schema, template_doc, [&warning_count](const std::string& message) {
            if (warning_count < 20) {
                CNC_LOG_WARN("Legacy conversion: {}", message);
            }
            ++warning_count;
        });

    if (warning_count > 20) {
        CNC_LOG_WARN("Legacy conversion: {} total warnings (first 20 shown)", warning_count);
    }

    // Complete every decoded heap object from a default-constructed object
    // of its class: the live-globals template has empty heaps after
    // Clear_Scenario(), so decoded objects alone would miss NCO-only keys
    // (e.g. LineCount, IsRecentlyCreated) that strict FROM_JSON requires.
    // Only keys absent from the decoded object are filled, recursively.
    const std::function<void(nlohmann::json&, const nlohmann::json&)> fill_missing =
        [&fill_missing](nlohmann::json& dest, const nlohmann::json& defaults) {
            for (const auto& [key, value] : defaults.items()) {
                if (!dest.contains(key)) {
                    dest[key] = value;
                } else if (value.is_object() && dest[key].is_object()) {
                    fill_missing(dest[key], value);
                } else if (dest[key].type() != value.type() &&
                           !(dest[key].is_number() && value.is_number())) {
                    // Shape mismatch: legacy stored a pointer where NCO
                    // embeds a struct (e.g. HouseClass *Totals pointers vs
                    // UnitTrackerClass members). Use the default shape.
                    dest[key] = value;
                }
            }
        };
    const auto complete_heap = [&](const char* json_key, auto make_default) {
        CNC_LOG_DEBUG("Legacy conversion: completing {}", json_key);
        if (!converted.doc.contains("Objects") || !converted.doc["Objects"].contains(json_key) ||
            !converted.doc["Objects"][json_key].is_object()) {
            return;
        }
        nlohmann::json default_object;
        try {
            default_object = make_default();
        } catch (...) {
            CNC_LOG_WARN("Legacy conversion: could not build default template for {}", json_key);
            return;
        }
        if (!default_object.is_object()) {
            return;
        }
        for (const auto& [index, object] : converted.doc["Objects"][json_key].items()) {
            if (object.is_object()) {
                fill_missing(converted.doc["Objects"][json_key][index], default_object);
            }
        }
    };
    // Techno type `Class` fields are decoded as bare type ordinals, but
    // NCO JSON expects a {"Kind", "Instance"} reference object. Convert
    // here, where TdTypeConverter knows the enum string forms (including
    // INI patch aliases like HTNK).
    const auto techno_class_to_reference = [](nlohmann::json& heap, KindType kind, auto to_instance) {
        for (auto& [index, object] : heap.items()) {
            if (!object.is_object() || !object.contains("Class") || !object["Class"].is_number()) {
                continue;
            }
            const int ordinal = object["Class"].get<int>();
            nlohmann::json reference;
            reference["Kind"] = TdTypeConverter::To_String(kind);
            if (ordinal >= 0) {
                reference["Instance"] = to_instance(ordinal);
            }
            object["Class"] = reference;
        }
    };
    if (converted.doc.contains("Objects")) {
        auto& objects = converted.doc["Objects"];
        if (objects.contains("AircraftHeap")) {
            techno_class_to_reference(objects["AircraftHeap"], KIND_AIRCRAFT,
                                      [](int o) { return TdTypeConverter::To_String(static_cast<AircraftType>(o)); });
        }
        if (objects.contains("BuildingsHeap")) {
            techno_class_to_reference(objects["BuildingsHeap"], KIND_BUILDING,
                                      [](int o) { return TdTypeConverter::To_String(static_cast<StructType>(o)); });
        }
        if (objects.contains("BulletsHeap")) {
            techno_class_to_reference(objects["BulletsHeap"], KIND_BULLET,
                                      [](int o) { return TdTypeConverter::To_String(static_cast<BulletType>(o)); });
        }
        if (objects.contains("InfantryHeap")) {
            techno_class_to_reference(objects["InfantryHeap"], KIND_INFANTRY,
                                      [](int o) { return TdTypeConverter::To_String(static_cast<InfantryType>(o)); });
        }
        if (objects.contains("UnitsHeap")) {
            techno_class_to_reference(objects["UnitsHeap"], KIND_UNIT,
                                      [](int o) { return TdTypeConverter::To_String(static_cast<UnitType>(o)); });
        }
    }

    // NoInit construction + zeroing gives a key-complete template without
    // running constructors that validate heap membership (e.g. TeamTypeClass
    // fatals when constructed off-heap). TriggerClass is the exception: it
    // holds a std::optional<std::string> that memset would corrupt, and its
    // normal constructor is safe.
    complete_heap("HousesHeap", [&] { return Heap_Slot_Default_Object<HouseClass>(Houses, true); });
#ifndef REMASTER_BUILD
    // TD95 HouseClass has no handicap bias fields; the NoInit completion
    // template leaves them at fixed 0, which zeroes weapon firepower
    // (bullet Strength = Attack * FirepowerBias) and makes every unit
    // deal no damage. Restore the neutral bias of 1.0 for all houses.
    // The Remaster HouseClass carries real bias fields, decoded above.
    if (converted.doc.contains("Objects") && converted.doc["Objects"].contains("HousesHeap") &&
        converted.doc["Objects"]["HousesHeap"].is_object()) {
        for (auto& [_key, house] : converted.doc["Objects"]["HousesHeap"].items()) {
            if (house.is_object()) {
                for (const char* key : {"FirepowerBias", "GroundspeedBias", "AirspeedBias", "ArmorBias",
                                        "ROFBias", "CostBias", "BuildSpeedBias", "RepairDelay", "BuildDelay"}) {
                    house[key] = "1";
                }
            }
        }
    }
#endif
    complete_heap("TeamTypesHeap", [&] { return Heap_Slot_Default_Object<TeamTypeClass>(TeamTypes, true); });
    complete_heap("TeamsHeap", [&] { return Heap_Slot_Default_Object<TeamClass>(Teams, true); });
    complete_heap("TriggersHeap", [&] { return Heap_Slot_Default_Object<TriggerClass>(Triggers, true); });
    complete_heap("AircraftHeap", [&] { return Heap_Slot_Default_Object<AircraftClass>(Aircraft, false); });
    complete_heap("AnimsHeap", [&] { return Heap_Slot_Default_Object<AnimClass>(Anims, false); });
    complete_heap("BuildingsHeap", [&] { return Heap_Slot_Default_Object<BuildingClass>(Buildings, false); });
    complete_heap("BulletsHeap", [&] { return Heap_Slot_Default_Object<BulletClass>(Bullets, false); });
    complete_heap("InfantryHeap", [&] { return Heap_Slot_Default_Object<InfantryClass>(Infantry, false); });
    complete_heap("OverlaysHeap", [&] { return Heap_Slot_Default_Object<OverlayClass>(Overlays, false); });
    complete_heap("SmudgesHeap", [&] { return Heap_Slot_Default_Object<SmudgeClass>(Smudges, false); });
    complete_heap("TemplatesHeap", [&] { return Heap_Slot_Default_Object<TemplateClass>(Templates, false); });
    complete_heap("TerrainsHeap", [&] { return Heap_Slot_Default_Object<TerrainClass>(Terrains, false); });
    complete_heap("UnitsHeap", [&] { return Heap_Slot_Default_Object<UnitClass>(Units, false); });
    complete_heap("FactoriesHeap", [&] { return Heap_Slot_Default_Object<FactoryClass>(Factories, false); });

    // Cells: complete each decoded cell from a default-constructed
    // CellClass so NCO-only keys (IsMappedByPlayerMask, OverrideLand,
    // CTFFlag, ...) that the legacy layout does not carry are present.
    if (converted.doc.contains("GameMap") && converted.doc["GameMap"].contains("Array") &&
        converted.doc["GameMap"]["Array"].is_object()) {
        try {
            const CellClass default_cell;
            const nlohmann::json default_json = nlohmann::json(default_cell);
            if (default_json.is_object()) {
                for (auto& [_key, cell] : converted.doc["GameMap"]["Array"].items()) {
                    if (cell.is_object()) {
                        fill_missing(cell, default_json);
#ifndef REMASTER_BUILD
                        // TD95 tracks a single visibility flag per cell;
                        // NCO draws from the per-house masks instead.
                        // Attribute the legacy flags to the player house
                        // so explored terrain is not drawn as shroud.
                        // The Remaster CellClass carries the per-house
                        // masks directly, so no re-derivation is needed.
                        const auto player_bit = 1u << converted.header.house_ordinal;
                        if (cell.value("IsVisible", false)) {
                            cell["IsVisibleByPlayerMask"] = player_bit;
                        }
                        if (cell.value("IsMapped", false)) {
                            cell["IsMappedByPlayerMask"] = player_bit;
                        }
#endif
                    }
                }
            }
        } catch (...) {
            CNC_LOG_WARN("Legacy conversion: could not build default template for CellClass");
        }
    }

#ifndef REMASTER_BUILD
    // Display/Power/Sidebar geometry in the legacy MouseClass block decodes
    // with a 1-byte layout drift (generated offsets read 1 byte high from
    // DisplayClass onward), so restore those resolution-derived keys from a
    // fresh live-globals snapshot instead of trusting the decode. The
    // Remaster MouseClass layout is exact, so its decoded geometry is kept.
    {
        SaveGame_v1 geometry_template;
        geometry_template.Read_Globals();
        const nlohmann::json& fresh_map = geometry_template.GameMap;
        if (converted.doc.contains("GameMap") && converted.doc["GameMap"].is_object() && fresh_map.is_object()) {
            for (const char* key : {"Credits", "TacLeptonWidth", "TacLeptonHeight", "TacPixelX", "TacPixelY",
                                    "BandX", "BandY", "NewX", "NewY", "RadX", "RadOffX", "RadY", "RadOffY",
                                    "RadWidth", "RadHeight", "RadIWidth", "RadIHeight", "RadPWidth",
                                    "RadPHeight", "RadarX", "RadarY", "RadarCell", "RadarWidth",
                                    "RadarCellWidth", "RadarHeight", "RadarCellHeight", "PowX", "PowY",
                                    "PowWidth", "PowHeight", "PowLineSpace", "PowLineWidth", "SideX", "SideY",
                                    "SideBarWidth", "SideWidth", "SideHeight", "TopHeight", "MaxVisible",
                                    "ButtonOneWidth", "ButtonTwoWidth", "ButtonThreeWidth", "ButtonHeight",
                                    "ZoomFactor", "PixelPtr", "XSize", "YSize", "Size"}) {
                if (fresh_map.contains(key)) {
                    converted.doc["GameMap"][key] = fresh_map[key];
                }
            }
        }
    }
#endif

    // Keep the view at the saved position: the fixture's
    // DesiredTacticalCoord decodes as 0, which would make the first
    // draw scroll the view to the map corner. And clear transient
    // input modes decoded from the drifted bitfield group (repair,
    // sell, ion-targetting, rubber-band): leaving them set makes
    // clicks preempt unit selection instead of selecting.
    if (converted.doc.contains("GameMap") && converted.doc["GameMap"].is_object()) {
        auto& game_map = converted.doc["GameMap"];
        if (game_map.contains("TacticalCoord")) {
            game_map["DesiredTacticalCoord"] = game_map["TacticalCoord"];
        }
        game_map["IsRepairMode"] = false;
        game_map["IsSellMode"] = false;
        game_map["IsTargettingMode"] = "00";
        game_map["IsRubberBand"] = false;
        game_map["IsTentative"] = false;
        // IsAutoScroll is a user preference (constructor default true);
        // the drifted bitfield decode flips it to false, which disables
        // edge scrolling (ScrollClass::AI only scrolls on mouse hold).
        game_map["IsAutoScroll"] = true;
    }

    // SidebarClass::Column is StripClass[COLUMNS]; the legacy MouseClass
    // decode flattens its elements by dotted name, so the second column
    // overwrites the first and yields a single object instead of an array.
    // Duplicate the decoded object into a two-element array (the sidebar
    // recalculates strip geometry on load, so identical columns are fine).
    if (converted.doc.contains("GameMap") && converted.doc["GameMap"].contains("Column") &&
        converted.doc["GameMap"]["Column"].is_object()) {
        auto columns = nlohmann::json::array({converted.doc["GameMap"]["Column"], converted.doc["GameMap"]["Column"]});
        // Buildables is BuildType[30] in NCO; the legacy decode flattened it
        // to a single (mistyped) object. The sidebar rebuilds buildable
        // lists on load, so fabricate empty entries.
        nlohmann::json buildables = nlohmann::json::array();
        for (int i = 0; i < 30; ++i) {
            buildables.push_back({{"BuildableType", "NONE"}, {"Factory", -1},
                                  {"BuildableViaCapture", false}, {"BuildableID", "NONE"}});
        }
        for (auto& column : columns) {
            if (column.is_object()) {
                column["Buildables"] = buildables;
            }
        }
        converted.doc["GameMap"]["Column"] = columns;
    }

    // Template-snapshot VectorClass objects can be internally inconsistent
    // (e.g. GameHouseTriggers with _items entries but _vector_size 0),
    // which crashes VectorClass::FROM_JSON when it resizes to _vector_size
    // and then indexes _items. Grow _vector_size to fit every _items key.
    const std::function<void(nlohmann::json&)> fix_vector_sizes = [&fix_vector_sizes](nlohmann::json& node) {
        if (node.is_object()) {
            if (node.contains("_items") && node["_items"].is_object() && node.contains("_vector_size")) {
                std::uint32_t needed = 0;
                for (const auto& [key, _value] : node["_items"].items()) {
                    try {
                        needed = std::max(needed, static_cast<std::uint32_t>(std::stoi(key)) + 1);
                    } catch (const std::invalid_argument&) {
                    }
                }
                if (node["_vector_size"].is_number()) {
                    needed = std::max(needed, static_cast<std::uint32_t>(node["_vector_size"].get<std::uint64_t>()));
                }
                node["_vector_size"] = needed;
            }
            for (auto& [_key, value] : node.items()) {
                fix_vector_sizes(value);
            }
        } else if (node.is_array()) {
            for (auto& value : node) {
                fix_vector_sizes(value);
            }
        }
    };
    fix_vector_sizes(converted.doc);

    if (const char* dump_path = std::getenv("NCO_DEBUG_DUMP_LEGACY_JSON"); dump_path != nullptr) {
        std::ofstream dump_stream(dump_path);
        dump_stream << converted.doc.dump(1);
    }

    SaveGame_v1 save;
    if (!save.Load_From_Json(converted.doc)) {
        return std::nullopt;
    }
    return Hydrate(Build_Legacy_Header(converted), save);
}

} // namespace

std::optional<SaveGameHeader> SaveGameResolver::Load_Header(const std::string& path)
{
    SaveGameHeader header;

    if (SaveGameHeader::From_File(path, header)) {
        if (std::ranges::contains(Supported_Save_Versions, header.Version)) {
            return header;
        }
        CNC_LOGGER_ERROR("Save game version '{}' is unsupported, file path: {}", header.Version, path);
        return std::nullopt;
    }

    // Phase 2b: a legacy binary save under the same file name — synthesize
    // a v1 header so the load dialog lists it as valid instead of "(old)".
    // The full conversion still happens in Load().
    if (const auto full_path = Resolve_Full_Path(path); full_path.has_value()) {
        std::vector<std::byte> data;
        if (Read_All_Bytes(*full_path, data)) {
            LegacySaveParser::LegacyHeaderInfo info;
            if (LegacySaveParser::Try_Read_Legacy_Header(data, info) &&
#ifdef REMASTER_BUILD
                info.version == LegacySaveParser::Get_Remaster_Schema().savegame_version) {
#else
                info.version == LegacySaveParser::Get_Td95_Schema().savegame_version) {
#endif
                SaveGameHeader legacy_header;
                legacy_header.Version = SaveGame_v1::Version_Name;
                legacy_header.ScenarioGameType = "NORMAL";
                legacy_header.ScenarioID = static_cast<int>(info.scenario);
                legacy_header.ScenarioDirection = "NONE";
                legacy_header.ScenarioVariation = "NONE";
                legacy_header.ScenarioName = std::nullopt;
                const auto house = House_Ordinal_To_String(info.house_ordinal);
                legacy_header.PlayerHouseType = house.empty() ? "GOODGUY" : house;
                legacy_header.PlayerActsLikeType = legacy_header.PlayerHouseType;
                legacy_header.PlayerType = "GDI";
                legacy_header.Description = info.description;
                legacy_header.ScreenshotBase64.clear();
                return legacy_header;
            }
        }
    }

    return std::nullopt;
}

std::optional<SaveGameHeader> SaveGameResolver::Load(const std::string& path)
{
    const auto full_path = Resolve_Full_Path(path);
    if (!full_path.has_value()) {
        return std::nullopt;
    }

    const auto first_byte = First_Non_Whitespace_Byte(*full_path);
    if (first_byte.has_value() && *first_byte == '{') {
        SaveGameHeader header;
        if (!SaveGameHeader::From_File(path, header)) {
            return std::nullopt;
        }
        if (header.Version == SaveGame_v1::Version_Name) {
            CNC_LOGGER_INFO("Loading save game version '{}' from file: {}", SaveGame_v1::Version_Name, path);
            if (SaveGame_v1 save; save.Load_From_File(path)) {
                return Hydrate(header, save);
            }
        } else {
            CNC_LOGGER_ERROR("Save game version '{}' is unsupported, file path: {}", header.Version, path);
        }
        return std::nullopt;
    }

    // Binary file: treat as a legacy save (TD95 in the standalone build,
    // Remaster DLL save in the Remaster build) and auto-convert it.
    CNC_LOGGER_INFO("Non-JSON save game file detected, attempting legacy conversion: {}", path);
    return Load_Legacy(path);
}
