#include "legacy_converter.h"

#include <cstring>
#include <format>
#include <stdexcept>

#ifdef REMASTER_BUILD
#include "legacy_schema_remaster.h"
#else
#include "legacy_schema_td95.h"
#endif

namespace LegacySaveParser {
namespace {

constexpr int32_t kTargetMask = 0xFFFF;

int32_t Reencode_Target(int32_t legacy_coded)
{
    const auto legacy = static_cast<uint16_t>(legacy_coded & kTargetMask);
    return static_cast<int32_t>(((legacy & 0xF000u) << 12) | (legacy & 0x0FFFu));
}

const ClassLayout& Require_Class(const LegacySchema& schema, const char* name)
{
    const auto* layout = schema.Find_Class(name);
    if (layout == nullptr) {
        throw LegacyCursorError(std::string("legacy schema is missing class ") + name);
    }
    return *layout;
}

std::string Read_Fixed_String(LegacyCursor& cursor, std::size_t length)
{
    return cursor.Read_CString(length);
}

nlohmann::json& Ensure_Object(nlohmann::json& parent, const char* key)
{
    if (!parent.contains(key) || !parent[key].is_object()) {
        parent[key] = nlohmann::json::object();
    }
    return parent[key];
}

// Deep-merge decoded `source` over template `dest`: objects recurse, all
// other value kinds replace. Keys present only in dest are preserved.
void Overlay(nlohmann::json& dest, const nlohmann::json& source)
{
    for (const auto& [key, value] : source.items()) {
        if (value.is_object() && dest.contains(key) && dest[key].is_object()) {
            Overlay(dest[key], value);
        } else if (value.is_string() && value.get<std::string>().empty() && dest.contains(key) &&
                   dest[key].is_string() && !dest[key].get<std::string>().empty()) {
            // Unmapped enum decoded to "": keep the template's valid value
            // rather than clobbering it with an unparseable placeholder.
        } else {
            dest[key] = value;
        }
    }
}

// Merge a decoded heap object over the template object with the same index,
// preserving template-only keys (fields the legacy build did not have).
void Overlay_Heap(nlohmann::json& dest_heap, const nlohmann::json& decoded_heap)
{
    if (!dest_heap.is_object()) {
        dest_heap = nlohmann::json::object();
    }
    for (const auto& [index, object] : decoded_heap.items()) {
        if (!dest_heap.contains(index) || !dest_heap[index].is_object() || !object.is_object()) {
            dest_heap[index] = object;
        } else {
            Overlay(dest_heap[index], object);
        }
    }
}

std::vector<int32_t> Read_Layer(LegacyCursor& cursor)
{
    const int32_t count = cursor.Read_I32();
    if (count < 0 || count > (1 << 16)) {
        throw LegacyCursorError("Read_Layer: implausible count " + std::to_string(count));
    }
    std::vector<int32_t> entries;
    entries.reserve(static_cast<std::size_t>(count));
    for (int32_t i = 0; i < count; ++i) {
        entries.push_back(Reencode_Target(cursor.Read_I32()));
    }
    return entries;
}

// TD95 numbers cells on a 64-wide grid (ORIGINAL_MAP_CELL_W); NCO's
// MEGAMAPS build numbers them on a 128-wide grid. Translate legacy
// cell numbers before keying GameMap.Array / GameCellTriggers and
// before storing ZoneCell / RadarCell, or every row after the first
// lands on the wrong cell. The Remaster build is 64-wide like NCO's
// Remaster variant, so its cell numbers pass through unchanged.
int32_t Legacy_Cell_To_Nco(int32_t legacy_cell)
{
#ifdef REMASTER_BUILD
    return legacy_cell;
#else
    return (legacy_cell % 64) + (legacy_cell / 64) * 128;
#endif
}

void Read_Cells(LegacyCursor& cursor, const LegacySchema& schema, nlohmann::json& game_map,
                const WarningCallback& warn)
{
    const auto& cell_layout = Require_Class(schema, "CellClass");
    const uint32_t count = cursor.Read_U32();
    if (count > 100000) {
        throw LegacyCursorError("Read_Cells: implausible cell count " + std::to_string(count));
    }
    auto& array = Ensure_Object(game_map, "Array");
    for (uint32_t i = 0; i < count; ++i) {
        const int16_t cell_number = cursor.Read_I16();
        auto block = Read_Framed_Object(cursor, cell_layout, warn);
        auto decoded = Decode_Raw_Block(cell_layout, std::span<const std::byte>(block.data(), block.size()), schema, warn);
        // NCO expects Flag as an 8-char std::bitset string (bit 0 = Center).
        // The schema decodes the Flag union as a raw UInt32, so rebuild the
        // bitset from its low byte at the layout's Flag offset (28 in TD95,
        // 36 in the Remaster).
        for (const auto& candidate : cell_layout.fields) {
            if (candidate.json_name == "Flag" && candidate.offset < block.size()) {
                const auto flag_byte = std::to_integer<uint8_t>(block[candidate.offset]);
                std::string flag_string(8, '0');
                for (int bit = 0; bit < 8; ++bit) {
                    flag_string[static_cast<std::size_t>(7 - bit)] = (flag_byte & (1u << bit)) ? '1' : '0';
                }
                decoded["Flag"] = flag_string;
            }
        }
        // Optional coded trigger pointer, present iff the IsTrigger bit (4)
        // of the first stored byte group is set.
        const bool is_trigger = !block.empty() && ((std::to_integer<uint8_t>(block[0]) >> 4) & 1u) != 0;
        int32_t trigger_target = 0;
        if (is_trigger) {
            trigger_target = Reencode_Target(cursor.Read_I32());
        }
        const std::string key = std::to_string(Legacy_Cell_To_Nco(cell_number));
        if (array.contains(key) && array[key].is_object() && decoded.is_object()) {
            Overlay(array[key], decoded);
        } else {
            array[key] = decoded;
        }
        (void)trigger_target; // collected separately via a replay cursor
    }
}

// Second pass over the cell section is avoided: Read_Cells records trigger
// targets into a side table through this helper type, filled by the main
// walk. (Implemented inline in Convert_To_Json via a re-decode-free approach
// below: see Collect_Cell_Triggers.)
struct CellTriggerRecord {
    int16_t cell = 0;
    int32_t target = 0;
};

std::vector<CellTriggerRecord> Collect_Cell_Triggers(LegacyCursor& cursor, const LegacySchema& schema,
                                                     const WarningCallback& warn)
{
    // Re-walk only the cell section is not possible after the fact, so this
    // is called from Convert_To_Json through a capturing cursor copy made
    // before Read_Cells. Kept as a free function for testability.
    const auto& cell_layout = Require_Class(schema, "CellClass");
    const uint32_t count = cursor.Read_U32();
    std::vector<CellTriggerRecord> records;
    for (uint32_t i = 0; i < count; ++i) {
        const int16_t cell_number = cursor.Read_I16();
        auto block = Read_Framed_Object(cursor, cell_layout, warn);
        if (!block.empty() && ((std::to_integer<uint8_t>(block[0]) >> 4) & 1u) != 0) {
            records.push_back({static_cast<int16_t>(Legacy_Cell_To_Nco(cell_number)),
                               Reencode_Target(cursor.Read_I32())});
        }
    }
    return records;
}

nlohmann::json Read_Score(LegacyCursor& cursor, const nlohmann::json& template_score)
{
    const int32_t prefix = cursor.Read_I32();
    if (prefix < 44 || prefix > (1 << 20)) {
        throw LegacyCursorError("Read_Score: implausible size prefix " + std::to_string(prefix));
    }
    const auto block = cursor.Read_Raw_Block(static_cast<std::size_t>(prefix));
    // ScoreClass is a plain 11 x int32 after the 4-byte vtable slot.
    static const char* kFields[] = {"Score", "NKilled", "GKilled", "CKilled", "NBKilled", "GBKilled",
                                    "CBKilled", "NHarvested", "GHarvested", "CHarvested", "ElapsedTime"};
    nlohmann::json score = template_score.is_object() ? template_score : nlohmann::json::object();
    for (std::size_t i = 0; i < 11 && 4 + 4 * (i + 1) <= block.size(); ++i) {
        score[kFields[i]] = static_cast<int32_t>(LegacyCursor::Read_SLE(block.data(), block.size(), 4 + 4 * i, 4));
    }
    return score;
}

nlohmann::json Read_Base(LegacyCursor& cursor, const LegacySchema& schema, const nlohmann::json& template_base,
                         const WarningCallback& warn)
{
    const int32_t prefix = cursor.Read_I32();
    if (prefix != 29) {
        if (warn) {
            warn("Read_Base: size prefix " + std::to_string(prefix) + " != 29; continuing best-effort");
        }
    }
    const int32_t house_ordinal = cursor.Read_I8();
    const int32_t num_struct = cursor.Read_I32();
    if (num_struct < 0 || num_struct > 10000) {
        throw LegacyCursorError("Read_Base: implausible node count " + std::to_string(num_struct));
    }
    nlohmann::json nodes = nlohmann::json::array();
    for (int32_t i = 0; i < num_struct; ++i) {
        const int32_t type_ordinal = cursor.Read_I8();
        const uint32_t coord = cursor.Read_U32();
        nlohmann::json node;
        node["Type"] = Resolve_Enum_Name(schema, "StructType", type_ordinal, 1, warn, "BaseClass");
        node["Coord"] = coord;
        nodes.push_back(node);
    }
    nlohmann::json base = template_base.is_object() ? template_base : nlohmann::json::object();
    // BaseClass::Nodes is a DynamicVectorClass: {_items, _vector_size,
    // ActiveCount, GrowthStep} with unsigned _vector_size.
    nlohmann::json items = nlohmann::json::object();
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        items[std::to_string(i)] = nodes[i];
    }
    const std::uint32_t growth_step = template_base.is_object() &&
                                              template_base.contains("Nodes") &&
                                              template_base["Nodes"].contains("GrowthStep") &&
                                              template_base["Nodes"]["GrowthStep"].is_number()
                                          ? static_cast<std::uint32_t>(template_base["Nodes"]["GrowthStep"].get<std::uint64_t>())
                                          : 10u;
    base["Nodes"] = {{"_items", items},
                     {"_vector_size", static_cast<std::uint32_t>(nodes.size())},
                     {"ActiveCount", static_cast<std::int64_t>(nodes.size())},
                     {"GrowthStep", static_cast<std::int64_t>(growth_step)}};
    base["House"] = Resolve_Enum_Name(schema, "HousesType", house_ordinal, 1, warn, "BaseClass");
    return base;
}

} // namespace

// Offset of the 53-byte save header within `data`, or data.size() when the
// prefix is malformed. TD95 saves carry the header at offset 0; Remaster
// saves prepend the DLLExportClass::Save prologue (DLL API version, fixed
// 229-byte multiplayer block, six size-prefixed SidebarGlyphxClass saves,
// SpecialClass (140 bytes), a super-weapons bool, and 4095 zero bytes of
// expansion padding).
std::size_t Legacy_Header_Offset(std::span<const std::byte> data)
{
#ifdef REMASTER_BUILD
    try {
        LegacyCursor cursor(data);
        (void)cursor.Read_U32(); // CNC_DLL_API_VERSION
        cursor.Seek(cursor.Position() + 229);
        for (int i = 0; i < 6; ++i) { // MAX_PLAYERS size-prefixed sidebars
            const int32_t size = cursor.Read_I32();
            if (size < 0 || size > (1 << 20)) {
                return data.size();
            }
            cursor.Seek(cursor.Position() + static_cast<std::size_t>(size));
        }
        cursor.Seek(cursor.Position() + 140 + 1 + 4095); // SpecialClass, bool, padding
        return cursor.Position();
    } catch (const LegacyCursorError&) {
        return data.size();
    }
#else
    return 0;
#endif
}

bool Try_Read_Legacy_Header(std::span<const std::byte> data, LegacyHeaderInfo& out)
{
    const std::size_t header_offset = Legacy_Header_Offset(data);
    if (data.size() < header_offset + LEGACY_DESCRIP_MAX + 4 + 1 + 4) {
        return false;
    }
    LegacyCursor cursor(std::span<const std::byte>(data.data() + header_offset, data.size() - header_offset));
    std::string_view raw = cursor.Read_Bytes(LEGACY_DESCRIP_MAX);
    std::size_t end = raw.find_first_of("\0\r\n");
    out.description = std::string(raw.substr(0, end == std::string_view::npos ? raw.size() : end));
    out.scenario = cursor.Read_U32();
    out.house_ordinal = cursor.Read_I8();
    out.version = cursor.Read_U32();
    return true;
}

ConvertedDocument Convert_To_Json(std::span<const std::byte> data, const LegacySchema& schema,
                                  const nlohmann::json& template_doc, const WarningCallback& warn)
{
    LegacyCursor cursor(data);
    ConvertedDocument result;
    const std::size_t header_offset = Legacy_Header_Offset(data);
    if (!Try_Read_Legacy_Header(data, result.header)) {
        throw LegacyCursorError("Convert_To_Json: truncated file header");
    }
#ifdef REMASTER_BUILD
    if (schema.dll_api_version.has_value()) {
        LegacyCursor prologue(data);
        if (prologue.Read_U32() != *schema.dll_api_version) {
            throw LegacyCursorError("Convert_To_Json: CNC_DLL_API_VERSION mismatch");
        }
    }
#endif
    cursor.Seek(header_offset + LEGACY_DESCRIP_MAX + 4 + 1 + 4);
    if (result.header.version != schema.savegame_version) {
        throw LegacyCursorError("Convert_To_Json: SAVEGAME_VERSION mismatch (file 0x" +
                                std::to_string(result.header.version) + " != schema 0x" +
                                std::to_string(schema.savegame_version) + ")");
    }

    nlohmann::json doc = template_doc.is_object() ? template_doc : nlohmann::json::object();

    // Map: Theater byte, then the framed Mouse block, then the cell list.
    result.theater = cursor.Read_U8();
    {
        const auto& mouse_layout = Require_Class(schema, "MouseClass");
        auto block = Read_Framed_Object(cursor, mouse_layout, warn);
        auto decoded = Decode_Raw_Block(mouse_layout, std::span<const std::byte>(block.data(), block.size()), schema, warn);
        auto& game_map = Ensure_Object(doc, "GameMap");
        Overlay(game_map, decoded);
        // TD95's TiberiumGrowth/Spread arrays hold 50 cells; NCO's hold
        // MAP_CELL_W/2 (64). Pad with the last entry so the fixed-size
        // C++ arrays deserialize without an out-of-range access.
        for (const char* key : {"TiberiumGrowth", "TiberiumSpread"}) {
            if (game_map.contains(key) && game_map[key].is_array() && game_map[key].size() < 64) {
                const auto pad_value = game_map[key].empty() ? nlohmann::json(0) : game_map[key].back();
                while (game_map[key].size() < 64) {
                    game_map[key].push_back(pad_value);
                }
            }
        }
        // ZoneCell/RadarCell are legacy 64-wide cell numbers; translate
        // them to NCO's 128-wide numbering (identity for the Remaster
        // build). Re-read them from the raw block because the TD95
        // MouseClass layout drifts 1 byte past BandX; the Remaster
        // layout is exact.
        for (const char* key : {"ZoneCell", "RadarCell"}) {
            const FieldDescriptor* field = nullptr;
            for (const auto& candidate : mouse_layout.fields) {
                if (candidate.json_name == key) {
                    field = &candidate;
                    break;
                }
            }
            if (field == nullptr) {
                continue;
            }
#ifndef REMASTER_BUILD
            // RadarCell sits in the 1-byte-drift region of the generated
            // TD95 MouseClass layout (from BandX onward the generated
            // offsets read 1 byte high), so re-read it at the corrected
            // offset. The Remaster layout is exact; no correction needed.
            const uint32_t raw_offset = field->offset >= 313 ? field->offset - 1 : field->offset;
#else
            const uint32_t raw_offset = field->offset;
#endif
            if (raw_offset + field->size <= block.size()) {
                game_map[key] = Legacy_Cell_To_Nco(
                    static_cast<int32_t>(LegacyCursor::Read_ULE(block.data(), block.size(), raw_offset, field->size)));
            }
        }
        // The Theater byte is authoritative (it precedes the Mouse block).
        game_map["Theater"] = Resolve_Enum_Name(schema, "TheaterType", result.theater, 1, warn, "MouseClass");
#ifndef REMASTER_BUILD
        // HelpClass fields sit after a 1-byte layout drift in the generated
        // MouseClass (their offsets read 1 byte high), so they decode as
        // garbage. Help text is transient UI state; zero it rather than
        // render a bogus pointer-sized text id. The Remaster layout is
        // exact, so its HelpClass fields decode correctly.
        for (const char* key : {"Text", "DrawX", "DrawY", "Width", "Cost", "Color", "X", "Y"}) {
            game_map[key] = 0;
        }
#endif
        // Remember where the cell section starts so trigger pointers can be
        // collected without disturbing the main walk.
        const std::size_t cell_section_offset = cursor.Position();
        Read_Cells(cursor, schema, game_map, warn);
        // Collect cell trigger targets by replaying the cell section from a
        // scratch cursor; Read_Cells already consumed the real stream.
        if (doc.contains("GameCellTriggers") && doc["GameCellTriggers"].is_object()) {
            LegacyCursor replay(std::span<const std::byte>(data.data() + cell_section_offset,
                                                           data.size() - cell_section_offset));
            const auto records = Collect_Cell_Triggers(replay, schema, warn);
            auto& triggers = doc["GameCellTriggers"];
            if (!triggers.contains("_items") || !triggers["_items"].is_object()) {
                triggers["_items"] = nlohmann::json::object();
            }
            for (const auto& record : records) {
                triggers["_items"][std::to_string(record.cell)] = record.target;
            }
            triggers["ActiveCount"] = static_cast<int64_t>(triggers["_items"].size());
            const int64_t max_cell = records.empty() ? 0
                                                     : std::max_element(records.begin(), records.end(),
                                                                        [](const auto& a, const auto& b) {
                                                                            return a.cell < b.cell;
                                                                        })->cell;
            const int64_t template_size = triggers.contains("_vector_size") && triggers["_vector_size"].is_number()
                                              ? triggers["_vector_size"].get<int64_t>()
                                              : 0;
            // Must be stored unsigned: VectorClass::FROM_JSON asserts
            // JsonUnsignedInt (is_number_unsigned()).
            triggers["_vector_size"] = static_cast<uint32_t>(
                std::max<int64_t>(template_size, static_cast<int64_t>(max_cell) + 1));
        }
    }

    // Heaps, in upstream Save_Game order.
    struct HeapBinding {
        const char* class_name;
        const char* json_key;
    };
    static const HeapBinding kHeaps[] = {
        {"HouseClass", "HousesHeap"},       {"TeamTypeClass", "TeamTypesHeap"},
        {"TeamClass", "TeamsHeap"},         {"TriggerClass", "TriggersHeap"},
        {"AircraftClass", "AircraftHeap"},  {"AnimClass", "AnimsHeap"},
        {"BuildingClass", "BuildingsHeap"}, {"BulletClass", "BulletsHeap"},
        {"InfantryClass", "InfantryHeap"},  {"OverlayClass", "OverlaysHeap"},
        {"SmudgeClass", "SmudgesHeap"},     {"TemplateClass", "TemplatesHeap"},
        {"TerrainClass", "TerrainsHeap"},   {"UnitClass", "UnitsHeap"},
        {"FactoryClass", "FactoriesHeap"},
    };
    nlohmann::json decoded_triggers;
    for (const auto& binding : kHeaps) {
        const auto& layout = Require_Class(schema, binding.class_name);
        auto decoded = Read_Heap(cursor, layout, schema, warn);
        // TeamTypeClass::Class is serialized with exactly ClassCount
        // entries by NCO, not the full MAX_TEAM_CLASSCOUNT array, and its
        // elements must be stored as unsigned integers
        // (Assert_Json_Is_Array_Of_Exact_Size<JsonUnsignedInt>).
        if (std::strcmp(binding.class_name, "TeamTypeClass") == 0) {
            for (const auto& [index, object] : decoded.items()) {
                if (object.is_object() && object.contains("Class") && object["Class"].is_array() &&
                    object.contains("ClassCount") && object["ClassCount"].is_number()) {
                    const std::size_t count =
                        static_cast<std::size_t>(object["ClassCount"].get<int64_t>());
                    if (object["Class"].size() > count) {
                        auto& class_array = decoded[index]["Class"];
                        class_array.erase(class_array.begin() + static_cast<std::ptrdiff_t>(count), class_array.end());
                    }
                    for (auto& element : decoded[index]["Class"]) {
                        if (element.is_number_integer()) {
                            element = static_cast<uint32_t>(element.get<int64_t>());
                        }
                    }
                }
            }
        }
        // FootClass::Path is a CSV string in NCO JSON
        // (CONVERT_TD_ARRAY_FIELD_TO_JSON), not an array.
        for (const auto& [index, object] : decoded.items()) {
            if (object.is_object() && object.contains("Path") && object["Path"].is_array()) {
                std::string csv;
                for (const auto& element : object["Path"]) {
                    if (!csv.empty()) {
                        csv += ",";
                    }
                    csv += element.get<std::string>();
                }
                decoded[index]["Path"] = csv;
            }
        }
        if (std::strcmp(binding.json_key, "TriggersHeap") == 0) {
            decoded_triggers = decoded;
        }
        auto& objects = Ensure_Object(doc, "Objects");
        if (objects.contains(binding.json_key) && objects[binding.json_key].is_object()) {
            Overlay_Heap(objects[binding.json_key], decoded);
        } else {
            objects[binding.json_key] = decoded;
        }
    }

    // HouseTriggers: triggers whose House ordinal is a real house get filed
    // under that house (mirrors upstream TriggerClass::Load).
    if (doc.contains("GameHouseTriggers") && doc["GameHouseTriggers"].is_array() && decoded_triggers.is_object()) {
        for (const auto& [index, trigger] : decoded_triggers.items()) {
            const auto house = trigger.value("House", nlohmann::json());
            if (!house.is_string()) {
                continue;
            }
            const std::string name = house.get<std::string>();
            int house_index = -1;
            if (name == "GOODGUY") house_index = 0;
            else if (name == "BADGUY") house_index = 1;
            else if (name == "NEUTRAL") house_index = 2;
            else if (name == "JP") house_index = 3;
            if (house_index < 0 || static_cast<std::size_t>(house_index) >= doc["GameHouseTriggers"].size()) {
                continue;
            }
            auto& house_triggers = doc["GameHouseTriggers"][static_cast<std::size_t>(house_index)];
            if (!house_triggers.is_object()) {
                house_triggers = nlohmann::json::object();
            }
            if (!house_triggers.contains("_items") || !house_triggers["_items"].is_object()) {
                house_triggers["_items"] = nlohmann::json::object();
            }
            // Re-encode the trigger's heap index as an NCO TARGET for
            // KIND_TRIGGER (10 in KindType order; NCO kind occupies bits 24-31).
            const int32_t target = static_cast<int32_t>((10u << 24) | static_cast<uint32_t>(std::stoi(index)));
            house_triggers["_items"][std::to_string(house_triggers["_items"].size())] = target;
            house_triggers["ActiveCount"] = static_cast<int64_t>(house_triggers["_items"].size());
        }
    }

    // Logic layer, then the three Map layers.
    doc["GameLogic"] = nlohmann::json::array();
    for (const auto target : Read_Layer(cursor)) {
        doc["GameLogic"].push_back(target);
    }
    nlohmann::json layers = nlohmann::json::array();
    for (int i = 0; i < 3; ++i) {
        nlohmann::json layer = nlohmann::json::array();
        for (const auto target : Read_Layer(cursor)) {
            layer.push_back(target);
        }
        layers.push_back(layer);
    }
    doc["Layers"] = layers;

    // Score and AI Base.
    if (doc.contains("GameScore")) {
        doc["GameScore"] = Read_Score(cursor, doc["GameScore"]);
    } else {
        doc["GameScore"] = Read_Score(cursor, nlohmann::json::object());
    }
    if (doc.contains("AiBase")) {
        doc["AiBase"] = Read_Base(cursor, schema, doc["AiBase"], warn);
    } else {
        doc["AiBase"] = Read_Base(cursor, schema, nlohmann::json::object(), warn);
    }

    // Misc values (Save_Misc_Values order).
    const int32_t player_house_coded = cursor.Read_I32();
    (void)player_house_coded; // player house is taken from the file header
    const uint32_t misc_scenario = cursor.Read_U32();
    const int32_t frame = cursor.Read_I32();
    const std::string win_movie = Read_Fixed_String(cursor, MOVIE_BUFFER_SIZE);
    const std::string lose_movie = Read_Fixed_String(cursor, MOVIE_BUFFER_SIZE);
#ifdef REMASTER_BUILD
    // Remaster Save_Misc_Values writes one count + target list per house
    // (SelectedObjectsType::COUNT == HOUSE_COUNT); TD95 writes a single
    // unkeyed list. CurrentObject is a DynamicVectorArrayClass keyed by
    // house, and the legacy lists are not restored either way: selection
    // is left at the template value (best-effort) rather than guessing a
    // bucket.
    constexpr int32_t kSelectedHouseCount = 10;
#else
    constexpr int32_t kSelectedHouseCount = 1;
#endif
    for (int32_t h = 0; h < kSelectedHouseCount; ++h) {
        const int32_t selected_count = cursor.Read_I32();
        if (selected_count < 0 || selected_count > 10000) {
            throw LegacyCursorError("Convert_To_Json: implausible selected-object count");
        }
        for (int32_t i = 0; i < selected_count; ++i) {
            (void)Reencode_Target(cursor.Read_I32());
        }
    }
    if (warn) {
        warn("Convert_To_Json: CurrentObject selection not restored from legacy misc values; using template");
    }
    nlohmann::json waypoints = nlohmann::json::array();
    for (std::size_t i = 0; i < WAYPOINT_COUNT; ++i) {
        waypoints.push_back(static_cast<int32_t>(cursor.Read_I16()));
    }
    result.scen_dir = cursor.Read_I8();
    result.scen_var = cursor.Read_I8();
    const int32_t carry_over_money = cursor.Read_I32();
    const int32_t carry_over_percent = cursor.Read_I32();
    const uint32_t build_level = cursor.Read_U32();
    const std::string brief_movie = Read_Fixed_String(cursor, MOVIE_BUFFER_SIZE);
    nlohmann::json views = nlohmann::json::array();
    for (std::size_t i = 0; i < VIEW_COUNT; ++i) {
        views.push_back(static_cast<int32_t>(cursor.Read_I16()));
    }
    const int32_t end_count_down = cursor.Read_I32();
    const std::string briefing_text = Read_Fixed_String(cursor, MOVIE_BUFFER_SIZE);
    const std::string action_movie = Read_Fixed_String(cursor, MOVIE_BUFFER_SIZE);

    if (!cursor.At_End()) {
        throw LegacyCursorError("Convert_To_Json: trailing bytes after misc values (position " +
                                std::to_string(cursor.Position()) + " of " + std::to_string(cursor.Size()) + ")");
    }

    auto& state = Ensure_Object(doc, "ScenarioState");
    state["ScenarioNumber"] = misc_scenario;
    state["BriefText"] = briefing_text;
    state["BriefMovieName"] = brief_movie;
    state["WinMovieName"] = win_movie;
    state["LoseMovieName"] = lose_movie;
    state["ActionMovieName"] = action_movie;
    state["CarryOverMoney"] = carry_over_money;
    state["CarryOverPercent"] = carry_over_percent;
    state["BuildLevelNumber"] = build_level;
    state["FrameNumber"] = frame;
    state["EndCountdownNumber"] = end_count_down;
    state["Waypoints"] = waypoints;
    state["Views"] = views;
    // NCO-only fields (Difficulty, CDifficulty, TempleIoned,
    // AreThingiesEnabled, MultiPlayer*) keep template values.
    if (warn) {
        warn("Convert_To_Json: NCO-only ScenarioState fields (Difficulty, TempleIoned, AreThingiesEnabled, "
             "MultiPlayer*) defaulted from template");
    }
    // TD95 saves carry no Scen.FileName, and the template is usually blank
    // after Clear_Scenario(). Validate() rejects a blank ScenarioFileName,
    // so synthesize one with Set_Scenario_Name's pattern
    // ("SC<player><scenario:02d><dir><var>.INI") when the template lacks one.
    if (!state.contains("ScenarioFileName") || !state["ScenarioFileName"].is_string() ||
        state["ScenarioFileName"].get<std::string>().empty()) {
        const char player_prefix = result.header.house_ordinal == 0 ? 'G'
                                   : result.header.house_ordinal == 1 ? 'B'
                                   : result.header.house_ordinal == 2 ? 'C'
                                   : result.header.house_ordinal == 3 ? 'J'
                                   : result.header.house_ordinal >= 4 ? 'M'
                                                                      : 'G';
        const char dir_char = result.scen_dir == 1 ? 'W' : 'E';
        const char var_char = result.scen_var == 0 ? 'A' : result.scen_var == 1 ? 'B' : result.scen_var == 2 ? 'C'
                         : result.scen_var == 3 ? 'D' : 'L';
        state["ScenarioFileName"] =
            std::string("SC") + player_prefix + std::format("{:02d}", result.header.scenario) + dir_char + var_char +
            ".INI";
        if (warn) {
            warn("Convert_To_Json: ScenarioFileName synthesized as " + state["ScenarioFileName"].get<std::string>());
        }
    }

    result.doc = doc;
    return result;
}

} // namespace LegacySaveParser
