#include "legacy_heap_reader.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace LegacySaveParser {
namespace {

void Emit_Default(nlohmann::json& out, const FieldDescriptor& field, const WarningCallback& warn,
                  const std::string& context)
{
    if (field.json_name.empty()) {
        return;
    }
    if (field.default_json.has_value()) {
        try {
            out[field.json_name] = nlohmann::json::parse(*field.default_json);
        } catch (const nlohmann::json::exception&) {
            out[field.json_name] = nullptr;
        }
    } else {
        // Typed zero default: FROM_JSON asserts numbers/bools/strings,
        // so a null placeholder for a field that merely fell back
        // (e.g. MouseClass::Frame, one byte past the file's block)
        // would abort the whole load. Enums/arrays keep null; callers
        // overlay them over template values.
        switch (field.kind) {
        case FieldKind::Int8:
        case FieldKind::Int16:
        case FieldKind::Int32:
        case FieldKind::Int64:
        case FieldKind::Target:
        case FieldKind::CodedPointer:
        case FieldKind::HouseOrdinal:
        case FieldKind::TypeOrdinal:
            out[field.json_name] = int64_t{0};
            break;
        case FieldKind::UInt8:
        case FieldKind::UInt16:
        case FieldKind::UInt32:
        case FieldKind::UInt64:
            out[field.json_name] = uint64_t{0};
            break;
        case FieldKind::Float32:
            out[field.json_name] = 0.0f;
            break;
        case FieldKind::Bool:
            out[field.json_name] = false;
            break;
        case FieldKind::CharBuffer:
            out[field.json_name] = std::string{};
            break;
        default:
            out[field.json_name] = nullptr;
            break;
        }
    }
    if (warn) {
        warn(context + ": no usable source value for '" + field.json_name + "', using default");
    }
}

std::string Resolve_Enum(const LegacySchema& schema, const std::string& table_name, int64_t ordinal,
                         const FieldDescriptor& field, const WarningCallback& warn,
                         const std::string& context)
{
    return LegacySaveParser::Resolve_Enum_Name(schema, table_name, ordinal, field.size, warn, context);
}

nlohmann::json Decode_Scalar(std::span<const std::byte> block, const FieldDescriptor& field, FieldKind kind,
                             const LegacySchema& schema, const WarningCallback& warn, const std::string& context)
{
    switch (kind) {
    case FieldKind::Int8:
    case FieldKind::Int16:
    case FieldKind::Int32:
    case FieldKind::Int64:
        return LegacyCursor::Read_SLE(block.data(), block.size(), field.offset, field.size);
    case FieldKind::UInt8:
    case FieldKind::UInt16:
    case FieldKind::UInt32:
    case FieldKind::UInt64:
        return LegacyCursor::Read_ULE(block.data(), block.size(), field.offset, field.size);
    case FieldKind::Float32: {
        uint32_t bits = static_cast<uint32_t>(LegacyCursor::Read_ULE(block.data(), block.size(), field.offset, field.size));
        float value;
        std::memcpy(&value, &bits, sizeof(value));
        return value;
    }
    case FieldKind::Bool:
        return LegacyCursor::Read_ULE(block.data(), block.size(), field.offset, field.size) != 0;
    case FieldKind::Enum:
        return Resolve_Enum(schema, field.enum_table,
                            LegacyCursor::Read_SLE(block.data(), block.size(), field.offset, field.size), field, warn, context);
    case FieldKind::Target: {
        // Legacy TARGET: unsigned short, 12-bit mantissa / 4-bit kind.
        // NCO TARGET: int, 24-bit mantissa / 8-bit kind. Kind order is identical.
        uint16_t legacy = static_cast<uint16_t>(LegacyCursor::Read_ULE(block.data(), block.size(), field.offset, 2));
        return static_cast<int32_t>(((legacy & 0xF000u) << 12) | (legacy & 0x0FFFu));
    }
    case FieldKind::CodedPointer: {
        // Pointer slot coded by Code_All_Pointers(): TARGET in the low 16 bits.
        uint16_t legacy = static_cast<uint16_t>(LegacyCursor::Read_ULE(block.data(), block.size(), field.offset, 4) & 0xFFFFu);
        return static_cast<int32_t>(((legacy & 0xF000u) << 12) | (legacy & 0x0FFFu));
    }
    case FieldKind::HouseOrdinal:
        // Pointer slot coded as a HousesType ordinal (signed char in the
        // low byte), e.g. TechnoClass::House and HouseClass::Class.
        return LegacySaveParser::Resolve_Enum_Name(schema, "HousesType",
                                             LegacyCursor::Read_SLE(block.data(), block.size(), field.offset, 1), 1, warn, context);
    case FieldKind::TypeOrdinal:
        // Pointer slot coded as a bare type ordinal in the low 16 bits,
        // e.g. AircraftClass::Class (AircraftType). The caller maps the
        // ordinal to a {"Kind", "Instance"} reference for its heap.
        return LegacyCursor::Read_SLE(block.data(), block.size(), field.offset, 2);
    default:
        throw std::runtime_error("Decode_Scalar: unsupported kind");
    }
}

nlohmann::json Decode_Field(std::span<const std::byte> block, const FieldDescriptor& field,
                            const LegacySchema& schema, const WarningCallback& warn, const std::string& context)
{
    switch (field.kind) {
    case FieldKind::UInt8:
    case FieldKind::UInt16:
    case FieldKind::UInt32:
        if (field.json_name == "Allies") {
            // HouseClass::Allies is a plain unsigned bitmask in the legacy
            // layout, but NCO expects a HOUSE_COUNT-wide bitset string
            // (bit 0 = LSB, rightmost char). Emit it directly so the
            // self-ally bit survives instead of being replaced by the
            // completion default "0000000000".
            const std::uint32_t value = LegacyCursor::Read_ULE(block.data(), block.size(), field.offset, field.size);
            std::string bitset_string(10, '0');
            for (std::uint32_t bit = 0; bit < 10; ++bit) {
                bitset_string[9 - bit] = (value & (1u << bit)) ? '1' : '0';
            }
            return bitset_string;
        }
        return LegacyCursor::Read_ULE(block.data(), block.size(), field.offset, field.size);
    case FieldKind::CharBuffer: {
        std::string_view view(reinterpret_cast<const char*>(block.data() + field.offset), field.count);
        std::size_t end = view.find('\0');
        return std::string(view.substr(0, end == std::string_view::npos ? view.size() : end));
    }
    case FieldKind::TargetArray: {
        nlohmann::json array = nlohmann::json::array();
        for (uint32_t i = 0; i < field.count; ++i) {
            FieldDescriptor element = field;
            element.offset = field.offset + static_cast<std::size_t>(i) * field.size;
            element.kind = field.size == 4 ? FieldKind::CodedPointer : FieldKind::Target;
            // TARGET arrays are asserted with JsonUnsignedInt by
            // Object_Target_Array_From_Json; store them unsigned.
            array.push_back(static_cast<uint32_t>(
                Decode_Scalar(block, element, element.kind, schema, warn, context).get<int64_t>()));
        }
        return array;
    }
    case FieldKind::FixedArray: {
        nlohmann::json array = nlohmann::json::array();
        for (uint32_t i = 0; i < field.count; ++i) {
            FieldDescriptor element = field;
            element.offset = field.offset + static_cast<std::size_t>(i) * field.size;
            array.push_back(Decode_Scalar(block, element, field.element_kind, schema, warn, context));
        }
        return array;
    }
    case FieldKind::CodedPointer:
        return Decode_Scalar(block, field, FieldKind::CodedPointer, schema, warn, context);
    case FieldKind::BitfieldGroup: {
        uint32_t bits = static_cast<uint32_t>(LegacyCursor::Read_ULE(block.data(), block.size(), field.offset, field.size));
        nlohmann::json group = nlohmann::json::object();
        for (const auto& sub : field.subfields) {
            uint32_t mask = sub.width >= 32 ? 0xFFFFFFFFu : ((1u << sub.width) - 1u);
            uint32_t value = (bits >> sub.bit_offset) & mask;
            if (!sub.enum_table.empty()) {
                group[sub.json_name] = Resolve_Enum(schema, sub.enum_table, value, field, warn, context);
            } else if (sub.width > 1 && (sub.json_name == "IsTargettingMode" || sub.json_name == "NukePieces" ||
                                         sub.json_name == "Allies" || sub.json_name == "SpecialRadarFrame" ||
                                         sub.json_name == "RadarAnimFrame")) {
                // The only multi-bit bitfields NCO serializes as bitset
                // strings (BITFIELD_OF_WIDTH_TO_JSON): index 0 is the LSB.
                std::string bitset_string(sub.width, '0');
                for (uint32_t bit = 0; bit < sub.width; ++bit) {
                    bitset_string[static_cast<std::size_t>(sub.width - 1 - bit)] =
                        (value & (1u << bit)) ? '1' : '0';
                }
                group[sub.json_name] = bitset_string;
            } else {
                // NCO's BITFIELD_FROM_JSON does j.get<bool>() for every other
                // bitfield, including multi-bit ones like FlashCount.
                group[sub.json_name] = value != 0;
            }
        }
        return group;
    }
    default:
        return Decode_Scalar(block, field, field.kind, schema, warn, context);
    }
}

} // namespace

std::string Resolve_Enum_Name(const LegacySchema& schema, const std::string& table_name, int64_t ordinal,
                              uint32_t size, const WarningCallback& warn, const std::string& context)
{
    const EnumTable* table = schema.Find_Enum(table_name);
    if (table != nullptr && !table->converter_type.empty()) {
        // Preferred path: cast the stored ordinal to the NCO enum type and
        // let TdTypeConverter produce the string (prefix stripping and INI
        // patch aliases included), instead of enumerating member names.
        // Quirky cases are short-circuited first: Watcom packs small enums
        // to the smallest fitting type, so a 1/2-byte enum with values past
        // 127 is stored unsigned and a signed read goes negative.
        const int64_t candidates[] = {ordinal,
                                      (size == 1 || size == 2) && ordinal < 0
                                          ? ordinal + (size == 1 ? 256 : 65536)
                                          : ordinal};
        for (const int64_t candidate : candidates) {
            if (const auto name = Resolve_Enum_Via_Type_Converter(table->converter_type, candidate);
                name.has_value()) {
                return *name;
            }
        }
        // Hook unavailable (standalone tests) or ordinal unknown to the
        // converter: fall through to the by_ordinal table below, which
        // converter-backed tables leave empty, then to the default.
    }
    const auto lookup = [&](int64_t candidate) -> std::optional<std::string> {
        if (table == nullptr) {
            return std::nullopt;
        }
        std::size_t index;
        if (!table->ordinals.empty()) {
            const auto it = std::lower_bound(table->ordinals.begin(), table->ordinals.end(),
                                             static_cast<int32_t>(candidate));
            if (it == table->ordinals.end() || *it != candidate) {
                return std::nullopt;
            }
            index = static_cast<std::size_t>(it - table->ordinals.begin());
        } else {
            const int64_t contiguous = candidate - table->first_ordinal;
            if (contiguous < 0 || contiguous >= static_cast<int64_t>(table->by_ordinal.size())) {
                return std::nullopt;
            }
            index = static_cast<std::size_t>(contiguous);
        }
        std::string name = table->by_ordinal[index];
        if (name.empty()) {
            return std::nullopt;
        }
        if (!table->prefix.empty() && name.starts_with(table->prefix)) {
            name = name.substr(table->prefix.size());
        }
        for (const auto& [from, to] : table->renames) {
            if (name == from) {
                return to;
            }
        }
        return name;
    };
    if (const auto name = lookup(ordinal); name.has_value()) {
        return *name;
    }
    // Watcom packs enums to the smallest fitting type: a 1-byte enum whose
    // values exceed 127 is stored unsigned, so a signed read yields a
    // negative ordinal that is really ordinal + 256 (e.g. TemplateType).
    if (size == 1 || size == 2) {
        const int64_t unsigned_ordinal = ordinal + (size == 1 ? 256 : 65536);
        if (const auto name = lookup(unsigned_ordinal); name.has_value()) {
            return *name;
        }
    }
    // DirType is a 32-direction system: unnamed multiples of 8 are valid
    // facings, and NCO serializes them as decimal strings (the converter's
    // AllowNonEnumValuesInRange path), e.g. "8" for 8 degrees.
    if (table_name == "DirType") {
        const int64_t effective = (size == 1 && ordinal < 0) ? ordinal + 256 : ordinal;
        if (effective >= 0 && effective <= 254) {
            return std::to_string(effective);
        }
    }
    if (warn) {
        warn(context + ": enum '" + table_name + "' ordinal " + std::to_string(ordinal) + " unmapped, using '"
             + (table != nullptr ? table->default_name : std::string()) + "'");
    }
    return table != nullptr ? table->default_name : std::string{};
}


// Rebuild dotted field names ("Timer.Started") into nested objects
// ({"Timer": {"Started": ...}}) so they line up with NCO's nested-struct
// FROM_JSON expectations (e.g. TimerClass). Plain names pass through.
nlohmann::json Unflatten_Dotted(const nlohmann::json& flat)
{
    nlohmann::json nested = nlohmann::json::object();
    for (const auto& [key, value] : flat.items()) {
        const std::size_t dot = key.find('.');
        if (dot == std::string::npos) {
            nested[key] = value;
            continue;
        }
        nlohmann::json* parent = &nested;
        std::size_t start = 0;
        while (true) {
            const std::size_t next = key.find('.', start);
            const std::string part = key.substr(start, next == std::string::npos ? next : next - start);
            if (next == std::string::npos) {
                (*parent)[part] = value;
                break;
            }
            if (!(*parent).contains(part) || !(*parent)[part].is_object()) {
                (*parent)[part] = nlohmann::json::object();
            }
            parent = &(*parent)[part];
            start = next + 1;
        }
    }
    return nested;
}

nlohmann::json Decode_Raw_Block(const ClassLayout& layout, std::span<const std::byte> block,
                                const LegacySchema& schema, const WarningCallback& warn)
{
    if (block.empty() || layout.total_size == 0) {
        throw LegacyCursorError("Decode_Raw_Block: empty block or layout");
    }
    const std::string context = layout.name;
    const std::size_t block_size = block.size(); // file framing, not layout.total_size
    nlohmann::json out = nlohmann::json::object();
    for (const auto& field : layout.fields) {
        if (field.offset + field.size > layout.total_size && field.kind != FieldKind::CharBuffer
            && field.kind != FieldKind::TargetArray && field.kind != FieldKind::FixedArray) {
            // Only reject when the field overruns the schema's known layout;
            // the file's size prefix (trusted by Read_Framed_Object) may
            // legitimately differ by a byte or two.
            if (field.offset + field.size > layout.total_size + 8) {
                throw LegacyCursorError("Decode_Raw_Block: field '" + field.json_name + "' overruns "
                                        + layout.name + " total_size");
            }
        }
        if (field.kind == FieldKind::BitfieldGroup) {
            // Bitfield storage has no JSON name of its own: flatten each
            // subfield as a top-level key, matching NCO's flat
            // BITFIELD_FROM_JSON(field) expectations.
            try {
                const auto group = Decode_Field(block, field, schema, warn, context);
                for (const auto& [name, value] : group.items()) {
                    out[name] = value;
                }
            } catch (const std::exception& e) {
                for (const auto& sub : field.subfields) {
                    Emit_Default(out, FieldDescriptor{field.offset, field.size, FieldKind::Bool, sub.json_name, "", 0,
                                                      FieldKind::Int32, {}, std::nullopt},
                                 warn, context + " (bitfield decode failed: " + e.what() + ")");
                }
            }
            continue;
        }
        if (field.json_name.empty()) {
            // Upstream-only field: its bytes are consumed implicitly by the
            // fixed-size raw block; only report it once per class layout use.
            continue;
        }
        try {
            out[field.json_name] = Decode_Field(block, field, schema, warn, context);
        } catch (const std::exception& e) {
            // A field read past the file's block (schema describes a field
            // the shipped binary never had) defaults, like any other
            // unmapped value; it must not abort the whole conversion.
            // Structural truncation is already thrown by Read_Raw_Block.
            Emit_Default(out, field, warn, context + " (decode failed: " + e.what() + ")");
        }
    }
    return Unflatten_Dotted(out);
}

std::vector<std::byte> Read_Framed_Object(LegacyCursor& cursor, const ClassLayout& layout,
                                          const WarningCallback& warn)
{
    // Trust the size prefix stored in the file: it is the ground truth for
    // how many bytes this object occupies. The schema total_size is only a
    // cross-check (MouseClass is +1 in the generated schema vs. the fixture).
    int32_t prefix = cursor.Read_I32();
    if (prefix < 0 || prefix > (1 << 20)) {
        throw LegacyCursorError("Read_Framed_Object: implausible size prefix " + std::to_string(prefix)
                                + " for " + layout.name);
    }
    if (warn && static_cast<std::uint32_t>(prefix) != layout.total_size) {
        warn("Read_Framed_Object: size prefix " + std::to_string(prefix) + " != schema total_size "
             + std::to_string(layout.total_size) + " for " + layout.name + "; using file framing");
    }
    return cursor.Read_Raw_Block(static_cast<std::size_t>(prefix));
}

nlohmann::json Read_Heap(LegacyCursor& cursor, const ClassLayout& layout,
                         const LegacySchema& schema, const WarningCallback& warn)
{
    int32_t count = cursor.Read_I32();
    if (count < 0) {
        throw LegacyCursorError("Read_Heap: negative count for " + layout.name);
    }
    nlohmann::json heap = nlohmann::json::object();
    for (int32_t i = 0; i < count; ++i) {
        int32_t index = cursor.Read_I32();
        auto block = Read_Framed_Object(cursor, layout, warn);
        heap[std::to_string(index)] = Decode_Raw_Block(layout, std::span<const std::byte>(block.data(), block.size()), schema, warn);
    }
    return heap;
}

} // namespace LegacySaveParser
