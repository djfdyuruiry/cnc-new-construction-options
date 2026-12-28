#include "legacy_converter.h"

#include <bitset>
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

constexpr int32_t TARGET_MASK = 0xFFFF;

// Legacy TARGET (unsigned short, 16 bits) packs a kind in the top nibble
// and a mantissa in the low 12 bits:
//
//     bits 15..12: kind      bits 11..0: mantissa
//
// NCO's TARGET (int, 32 bits) widens both fields:
//
//     bits 31..24: kind      bits 23..0: mantissa
//
// KindType ordering is identical in both, so re-encoding is just moving
// the kind up 12 places and leaving the mantissa where it is.
constexpr uint16_t LEGACY_TARGET_KIND_MASK = 0xF000;      // top nibble (bits 12-15)
constexpr uint16_t LEGACY_TARGET_MANTISSA_MASK = 0x0FFF;  // low 12 bits
constexpr int NCO_KIND_SHIFT = 12;                       // bits 12-15 -> bits 24-31 (x4096)

int32_t Reencode_Target(int32_t legacy_coded)
{
    const auto legacy = static_cast<uint16_t>(legacy_coded & TARGET_MASK); // keep only the low 16 bits
    // & with the kind mask keeps just the kind (top nibble), then << moves
    // it 12 places left so it sits in bits 24-31. The mantissa & is the
    // low 12 bits, unchanged. | merges the two disjoint fields.
    const uint32_t kind = static_cast<uint32_t>(legacy & LEGACY_TARGET_KIND_MASK) << NCO_KIND_SHIFT;
    const uint32_t mantissa = legacy & LEGACY_TARGET_MANTISSA_MASK;
    return static_cast<int32_t>(kind | mantissa);
}

// Map widths, mirroring tiberiandawn/defines.h (MAP_CELL_W and
// ORIGINAL_MAP_CELL_W, both (1 << MAP_CELL_MAX_X_BITS)). defines.h itself
// needs game types, so the parser keeps these local copies. Under
// MEGAMAPS the NCO grid is 128 wide while legacy saves are 64 wide; the
// Remaster build does not define MEGAMAPS and its grid is 64 like NCO's.
#ifdef MEGAMAPS
constexpr int32_t NCO_MAP_CELL_WIDTH = 1 << 7;    // MAP_CELL_W: 128
constexpr int32_t LEGACY_MAP_CELL_WIDTH = 1 << 6; // ORIGINAL_MAP_CELL_W: 64
#else
constexpr int32_t NCO_MAP_CELL_WIDTH = 1 << 6;    // MAP_CELL_W: 64
constexpr int32_t LEGACY_MAP_CELL_WIDTH = NCO_MAP_CELL_WIDTH;
#endif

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
    const int32_t count = cursor.Read_Signed_32();
    if (count < 0 || count > (1 << 16)) {
        throw LegacyCursorError("Read_Layer: implausible count " + std::to_string(count));
    }
    std::vector<int32_t> entries;
    entries.reserve(static_cast<std::size_t>(count));
    for (int32_t i = 0; i < count; ++i) {
        entries.push_back(Reencode_Target(cursor.Read_Signed_32()));
    }
    return entries;
}

// Legacy saves number cells on a 64-wide grid. Under MEGAMAPS NCO
// numbers them on a 128-wide grid, so translate before keying
// GameMap.Array / GameCellTriggers and before storing ZoneCell /
// RadarCell, or every row after the first lands on the wrong cell.
// Without MEGAMAPS (Remaster) both grids are 64 wide and cell numbers
// pass through unchanged.
int32_t Legacy_Cell_To_Nco(int32_t legacy_cell)
{
#ifdef MEGAMAPS
    // Split the flat number into row and column: % keeps the remainder
    // after dividing by the row width (the column), / discards it
    // (the row). Rebuild with NCO's row width: row * NCO width + column.
    return (legacy_cell % LEGACY_MAP_CELL_WIDTH) + (legacy_cell / LEGACY_MAP_CELL_WIDTH) * NCO_MAP_CELL_WIDTH;
#else
    return legacy_cell;
#endif
}

void Read_Cells(LegacyCursor& cursor, const LegacySchema& schema, nlohmann::json& game_map,
                const WarningCallback& warn)
{
    const auto& cell_layout = Require_Class(schema, "CellClass");
    const uint32_t count = cursor.Read_Unsigned_32();
    if (count > 100000) {
        throw LegacyCursorError("Read_Cells: implausible cell count " + std::to_string(count));
    }
    auto& array = Ensure_Object(game_map, "Array");
    for (uint32_t i = 0; i < count; ++i) {
        const int16_t cell_number = cursor.Read_Signed_16();
        auto block = Read_Framed_Object(cursor, cell_layout, warn);
        auto decoded = Decode_Raw_Block(cell_layout, std::span<const std::byte>(block.data(), block.size()), schema, warn);
        // NCO expects Flag as an 8-char std::bitset string (bit 0 = Center).
        // The schema decodes the Flag union as a raw UInt32, so rebuild the
        // bitset from its low byte at the layout's Flag offset (28 in TD95,
        // 36 in the Remaster).
        for (const auto& candidate : cell_layout.Fields) {
            if (candidate.JsonName == "Flag" && candidate.Offset < block.size()) {
                // std::bitset::to_string prints bit 7 first and bit 0
                // last (rightmost), which is the 8-char string NCO's
                // Flag bitset expects (bit 0 = Center).
                const auto flag_byte = std::to_integer<uint8_t>(block[candidate.Offset]);
                decoded["Flag"] = std::bitset<8>(flag_byte).to_string();
            }
        }
        // Optional coded trigger pointer, present iff the IsTrigger bit (4)
        // of the first stored byte group is set. >> 4 drops the low 4 bits
        // (divides by 16), then & 1u keeps only the lowest remaining bit,
        // which is the old bit 4; non-zero means the flag is set.
        const bool is_trigger = !block.empty() && ((std::to_integer<uint8_t>(block[0]) >> 4) & 1u) != 0;
        int32_t trigger_target = 0;
        if (is_trigger) {
            trigger_target = Reencode_Target(cursor.Read_Signed_32());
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

// One cell that carries a coded trigger pointer: its cell number (already
// translated to NCO numbering) and the re-encoded TARGET of its trigger.
struct CellTriggerRecord {
    int16_t cell = 0;
    int32_t target = 0;
};

// Read_Cells consumes the real cursor and throws away the trigger pointer
// it reads for each flagged cell, so Convert_To_Json first remembers where
// the cell section starts and then calls this with a scratch cursor over
// just that section. This walks the cells a second time, decoding nothing
// except the trigger trailers, and returns one record per flagged cell.
std::vector<CellTriggerRecord> Collect_Cell_Triggers(LegacyCursor& cursor, const LegacySchema& schema,
                                                     const WarningCallback& warn)
{
    const auto& cell_layout = Require_Class(schema, "CellClass");
    const uint32_t count = cursor.Read_Unsigned_32();
    std::vector<CellTriggerRecord> records;
    for (uint32_t i = 0; i < count; ++i) {
        const int16_t cell_number = cursor.Read_Signed_16();
        auto block = Read_Framed_Object(cursor, cell_layout, warn);
        // Same IsTrigger test as Read_Cells: >> 4 then & 1u isolates bit 4.
        if (!block.empty() && ((std::to_integer<uint8_t>(block[0]) >> 4) & 1u) != 0) {
            records.push_back({static_cast<int16_t>(Legacy_Cell_To_Nco(cell_number)),
                               Reencode_Target(cursor.Read_Signed_32())});
        }
    }
    return records;
}

nlohmann::json Read_Score(LegacyCursor& cursor, const nlohmann::json& template_score)
{
    const int32_t prefix = cursor.Read_Signed_32();
    if (prefix < 44 || prefix > (1 << 20)) {
        throw LegacyCursorError("Read_Score: implausible size prefix " + std::to_string(prefix));
    }
    const auto block = cursor.Read_Raw_Block(static_cast<std::size_t>(prefix));
    // ScoreClass is a plain 11 x int32 after the 4-byte vtable slot.
    static const char* FIELDS[] = {"Score", "NKilled", "GKilled", "CKilled", "NBKilled", "GBKilled",
                                    "CBKilled", "NHarvested", "GHarvested", "CHarvested", "ElapsedTime"};
    nlohmann::json score = template_score.is_object() ? template_score : nlohmann::json::object();
    for (std::size_t i = 0; i < 11 && 4 + 4 * (i + 1) <= block.size(); ++i) {
        score[FIELDS[i]] = static_cast<int32_t>(LegacyCursor::Read_Signed_Little_Endian(block.data(), block.size(), 4 + 4 * i, 4));
    }
    return score;
}

nlohmann::json Read_Base(LegacyCursor& cursor, const LegacySchema& schema, const nlohmann::json& template_base,
                         const WarningCallback& warn)
{
    const int32_t prefix = cursor.Read_Signed_32();
    if (prefix != 29) {
        if (warn) {
            warn("Read_Base: size prefix " + std::to_string(prefix) + " != 29; continuing best-effort");
        }
    }
    const int32_t house_ordinal = cursor.Read_Signed_8();
    const int32_t num_struct = cursor.Read_Signed_32();
    if (num_struct < 0 || num_struct > 10000) {
        throw LegacyCursorError("Read_Base: implausible node count " + std::to_string(num_struct));
    }
    nlohmann::json nodes = nlohmann::json::array();
    for (int32_t i = 0; i < num_struct; ++i) {
        const int32_t type_ordinal = cursor.Read_Signed_8();
        const uint32_t coord = cursor.Read_Unsigned_32();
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
        (void)cursor.Read_Unsigned_32(); // CNC_DLL_API_VERSION
        cursor.Seek(cursor.Get_Position() + 229);
        for (int i = 0; i < 6; ++i) { // MAX_PLAYERS size-prefixed sidebars
            const int32_t size = cursor.Read_Signed_32();
            if (size < 0 || size > (1 << 20)) {
                return data.size();
            }
            cursor.Seek(cursor.Get_Position() + static_cast<std::size_t>(size));
        }
        cursor.Seek(cursor.Get_Position() + 140 + 1 + 4095); // SpecialClass, bool, padding
        return cursor.Get_Position();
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
    // Explicit length: a const char* overload would stop at the leading NUL
    // and trim nothing.
    std::size_t end = raw.find_first_of(std::string_view("\0\r\n", 3));
    out.Description = std::string(raw.substr(0, end == std::string_view::npos ? raw.size() : end));
    out.Scenario = cursor.Read_Unsigned_32();
    out.HouseOrdinal = cursor.Read_Signed_8();
    out.Version = cursor.Read_Unsigned_32();
    return true;
}

ConvertedDocument Convert_To_Json(std::span<const std::byte> data, const LegacySchema& schema,
                                  const nlohmann::json& template_doc, const WarningCallback& warn)
{
    LegacyCursor cursor(data);
    ConvertedDocument result;
    const std::size_t header_offset = Legacy_Header_Offset(data);
    if (!Try_Read_Legacy_Header(data, result.Header)) {
        throw LegacyCursorError("Convert_To_Json: truncated file header");
    }
#ifdef REMASTER_BUILD
    if (schema.DllApiVersion.has_value()) {
        LegacyCursor prologue(data);
        if (prologue.Read_Unsigned_32() != *schema.DllApiVersion) {
            throw LegacyCursorError("Convert_To_Json: CNC_DLL_API_VERSION mismatch");
        }
    }
#endif
    cursor.Seek(header_offset + LEGACY_DESCRIP_MAX + 4 + 1 + 4);
    if (result.Header.Version != schema.SaveGameVersion) {
        throw LegacyCursorError(std::format(
            "Convert_To_Json: SAVEGAME_VERSION mismatch (file 0x{:X} != schema 0x{:X})",
            result.Header.Version, schema.SaveGameVersion));
    }

    nlohmann::json doc = template_doc.is_object() ? template_doc : nlohmann::json::object();

    // Map: Theater byte, then the framed Mouse block, then the cell list.
    result.Theater = cursor.Read_Unsigned_8();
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
            for (const auto& candidate : mouse_layout.Fields) {
                if (candidate.JsonName == key) {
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
            const uint32_t raw_offset = field->Offset >= 313 ? field->Offset - 1 : field->Offset;
#else
            const uint32_t raw_offset = field->Offset;
#endif
            if (raw_offset + field->Size <= block.size()) {
                game_map[key] = Legacy_Cell_To_Nco(
                    static_cast<int32_t>(LegacyCursor::Read_Unsigned_Little_Endian(block.data(), block.size(), raw_offset, field->Size)));
            }
        }
        // The Theater byte is authoritative (it precedes the Mouse block).
        game_map["Theater"] = Resolve_Enum_Name(schema, "TheaterType", result.Theater, 1, warn, "MouseClass");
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
        const std::size_t cell_section_offset = cursor.Get_Position();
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
    static const HeapBinding HEAPS[] = {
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
    for (const auto& binding : HEAPS) {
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
            // KIND_TRIGGER (10 in KindType order). << 24 lifts the kind
            // into bits 24-31; | merges in the heap index in the low bits.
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

    // Misc values (Save_Misc_Values order). The first one written is
    // PlayerPtr, a coded pointer to the player's house. The house ordinal
    // is already in result.Header (read from the file header), so this
    // value is read only to keep the cursor aligned and then ignored.
    const int32_t player_house_coded = cursor.Read_Signed_32();
    (void)player_house_coded;
    const uint32_t misc_scenario = cursor.Read_Unsigned_32();
    const int32_t frame = cursor.Read_Signed_32();
    const std::string win_movie = Read_Fixed_String(cursor, MOVIE_BUFFER_SIZE);
    const std::string lose_movie = Read_Fixed_String(cursor, MOVIE_BUFFER_SIZE);
#ifdef REMASTER_BUILD
    // Remaster Save_Misc_Values writes one count + target list per house
    // (SelectedObjectsType::COUNT == HOUSE_COUNT); TD95 writes a single
    // unkeyed list. CurrentObject is a DynamicVectorArrayClass keyed by
    // house, and the legacy lists are not restored either way: selection
    // is left at the template value (best-effort) rather than guessing a
    // bucket.
    constexpr int32_t SELECTED_HOUSE_COUNT = 10;
#else
    constexpr int32_t SELECTED_HOUSE_COUNT = 1;
#endif
    for (int32_t h = 0; h < SELECTED_HOUSE_COUNT; ++h) {
        const int32_t selected_count = cursor.Read_Signed_32();
        if (selected_count < 0 || selected_count > 10000) {
            throw LegacyCursorError("Convert_To_Json: implausible selected-object count");
        }
        for (int32_t i = 0; i < selected_count; ++i) {
            (void)Reencode_Target(cursor.Read_Signed_32());
        }
    }
    if (warn) {
        warn("Convert_To_Json: CurrentObject selection not restored from legacy misc values; using template");
    }
    nlohmann::json waypoints = nlohmann::json::array();
    for (std::size_t i = 0; i < WAYPOINT_COUNT; ++i) {
        waypoints.push_back(static_cast<int32_t>(cursor.Read_Signed_16()));
    }
    result.ScenDir = cursor.Read_Signed_8();
    result.ScenVar = cursor.Read_Signed_8();
    const int32_t carry_over_money = cursor.Read_Signed_32();
    const int32_t carry_over_percent = cursor.Read_Signed_32();
    const uint32_t build_level = cursor.Read_Unsigned_32();
    const std::string brief_movie = Read_Fixed_String(cursor, MOVIE_BUFFER_SIZE);
    nlohmann::json views = nlohmann::json::array();
    for (std::size_t i = 0; i < VIEW_COUNT; ++i) {
        views.push_back(static_cast<int32_t>(cursor.Read_Signed_16()));
    }
    const int32_t end_count_down = cursor.Read_Signed_32();
    const std::string briefing_text = Read_Fixed_String(cursor, MOVIE_BUFFER_SIZE);
    const std::string action_movie = Read_Fixed_String(cursor, MOVIE_BUFFER_SIZE);

    if (!cursor.At_End()) {
        throw LegacyCursorError("Convert_To_Json: trailing bytes after misc values (position " +
                                std::to_string(cursor.Get_Position()) + " of " + std::to_string(cursor.Size()) + ")");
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
        const char player_prefix = result.Header.HouseOrdinal == 0 ? 'G'
                                   : result.Header.HouseOrdinal == 1 ? 'B'
                                   : result.Header.HouseOrdinal == 2 ? 'C'
                                   : result.Header.HouseOrdinal == 3 ? 'J'
                                   : result.Header.HouseOrdinal >= 4 ? 'M'
                                                                      : 'G';
        const char dir_char = result.ScenDir == 1 ? 'W' : 'E';
        const char var_char = result.ScenVar == 0 ? 'A' : result.ScenVar == 1 ? 'B' : result.ScenVar == 2 ? 'C'
                         : result.ScenVar == 3 ? 'D' : 'L';
        state["ScenarioFileName"] =
            std::string("SC") + player_prefix + std::format("{:02d}", result.Header.Scenario) + dir_char + var_char +
            ".INI";
        if (warn) {
            warn("Convert_To_Json: ScenarioFileName synthesized as " + state["ScenarioFileName"].get<std::string>());
        }
    }

    result.Doc = doc;
    return result;
}

} // namespace LegacySaveParser
