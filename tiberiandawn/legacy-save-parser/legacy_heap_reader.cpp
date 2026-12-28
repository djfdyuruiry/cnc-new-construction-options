#include "legacy_heap_reader.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace LegacySaveParser {
namespace {

void Emit_Default(nlohmann::json& out, const FieldDescriptor& field, const WarningCallback& warn,
                  const std::string& context)
{
    if (field.JsonName.empty()) {
        return;
    }
    if (field.DefaultJson.has_value()) {
        try {
            out[field.JsonName] = nlohmann::json::parse(*field.DefaultJson);
        } catch (const nlohmann::json::exception&) {
            out[field.JsonName] = nullptr;
        }
    } else {
        // Typed zero default: FROM_JSON asserts numbers/bools/strings,
        // so a null placeholder for a field that merely fell back
        // (e.g. MouseClass::Frame, one byte past the file's block)
        // would abort the whole load. Enums/arrays keep null; callers
        // overlay them over template values.
        switch (field.Kind) {
        case FieldKind::Int8:
        case FieldKind::Int16:
        case FieldKind::Int32:
        case FieldKind::Int64:
        case FieldKind::Target:
        case FieldKind::CodedPointer:
        case FieldKind::HouseOrdinal:
        case FieldKind::TypeOrdinal:
            out[field.JsonName] = int64_t{0};
            break;
        case FieldKind::UInt8:
        case FieldKind::UInt16:
        case FieldKind::UInt32:
        case FieldKind::UInt64:
            out[field.JsonName] = uint64_t{0};
            break;
        case FieldKind::Float32:
            out[field.JsonName] = 0.0f;
            break;
        case FieldKind::Bool:
            out[field.JsonName] = false;
            break;
        case FieldKind::CharBuffer:
            out[field.JsonName] = std::string{};
            break;
        default:
            out[field.JsonName] = nullptr;
            break;
        }
    }
    if (warn) {
        warn(context + ": no usable source value for '" + field.JsonName + "', using default");
    }
}

std::string Resolve_Enum(const LegacySchema& schema, const std::string& table_name, int64_t ordinal,
                         const FieldDescriptor& field, const WarningCallback& warn,
                         const std::string& context)
{
    return LegacySaveParser::Resolve_Enum_Name(schema, table_name, ordinal, field.Size, warn, context);
}

nlohmann::json Decode_Scalar(std::span<const std::byte> block, const FieldDescriptor& field, FieldKind kind,
                             const LegacySchema& schema, const WarningCallback& warn, const std::string& context)
{
    switch (kind) {
    case FieldKind::Int8:
    case FieldKind::Int16:
    case FieldKind::Int32:
    case FieldKind::Int64:
        return LegacyCursor::Read_Signed_Little_Endian(block.data(), block.size(), field.Offset, field.Size);
    case FieldKind::UInt8:
    case FieldKind::UInt16:
    case FieldKind::UInt32:
    case FieldKind::UInt64:
        return LegacyCursor::Read_Unsigned_Little_Endian(block.data(), block.size(), field.Offset, field.Size);
    case FieldKind::Float32: {
        uint32_t bits = static_cast<uint32_t>(LegacyCursor::Read_Unsigned_Little_Endian(block.data(), block.size(), field.Offset, field.Size));
        float value;
        std::memcpy(&value, &bits, sizeof(value));
        return value;
    }
    case FieldKind::Bool:
        return LegacyCursor::Read_Unsigned_Little_Endian(block.data(), block.size(), field.Offset, field.Size) != 0;
    case FieldKind::Enum:
        return Resolve_Enum(schema, field.EnumTable,
                            LegacyCursor::Read_Signed_Little_Endian(block.data(), block.size(), field.Offset, field.Size), field, warn, context);
    case FieldKind::Target: {
        // Legacy TARGET: unsigned short, 12-bit mantissa / 4-bit kind.
        // NCO TARGET: int, 24-bit mantissa / 8-bit kind. Kind order is identical.
        uint16_t legacy = static_cast<uint16_t>(LegacyCursor::Read_Unsigned_Little_Endian(block.data(), block.size(), field.Offset, 2));
        return static_cast<int32_t>(((legacy & 0xF000u) << 12) | (legacy & 0x0FFFu));
    }
    case FieldKind::CodedPointer: {
        // Pointer slot coded by Code_All_Pointers(): TARGET in the low 16 bits.
        uint16_t legacy = static_cast<uint16_t>(LegacyCursor::Read_Unsigned_Little_Endian(block.data(), block.size(), field.Offset, 4) & 0xFFFFu);
        return static_cast<int32_t>(((legacy & 0xF000u) << 12) | (legacy & 0x0FFFu));
    }
    case FieldKind::HouseOrdinal:
        // Pointer slot coded as a HousesType ordinal (signed char in the
        // low byte), e.g. TechnoClass::House and HouseClass::Class.
        return LegacySaveParser::Resolve_Enum_Name(schema, "HousesType",
                                             LegacyCursor::Read_Signed_Little_Endian(block.data(), block.size(), field.Offset, 1), 1, warn, context);
    case FieldKind::TypeOrdinal:
        // Pointer slot coded as a bare type ordinal in the low 16 bits,
        // e.g. AircraftClass::Class (AircraftType). The caller maps the
        // ordinal to a {"Kind", "Instance"} reference for its heap.
        return LegacyCursor::Read_Signed_Little_Endian(block.data(), block.size(), field.Offset, 2);
    default:
        throw std::runtime_error("Decode_Scalar: unsupported kind");
    }
}

nlohmann::json Decode_Field(std::span<const std::byte> block, const FieldDescriptor& field,
                            const LegacySchema& schema, const WarningCallback& warn, const std::string& context)
{
    switch (field.Kind) {
    case FieldKind::UInt8:
    case FieldKind::UInt16:
    case FieldKind::UInt32:
        if (field.JsonName == "Allies") {
            // HouseClass::Allies is a plain unsigned bitmask in the legacy
            // layout, but NCO expects a HOUSE_COUNT-wide bitset string
            // (bit 0 = LSB, rightmost char). Emit it directly so the
            // self-ally bit survives instead of being replaced by the
            // completion default "0000000000".
            const std::uint32_t value = LegacyCursor::Read_Unsigned_Little_Endian(block.data(), block.size(), field.Offset, field.Size);
            std::string bitset_string(10, '0');
            for (std::uint32_t bit = 0; bit < 10; ++bit) {
                bitset_string[9 - bit] = (value & (1u << bit)) ? '1' : '0';
            }
            return bitset_string;
        }
        return LegacyCursor::Read_Unsigned_Little_Endian(block.data(), block.size(), field.Offset, field.Size);
    case FieldKind::CharBuffer: {
        std::string_view view(reinterpret_cast<const char*>(block.data() + field.Offset), field.Count);
        std::size_t end = view.find('\0');
        return std::string(view.substr(0, end == std::string_view::npos ? view.size() : end));
    }
    case FieldKind::TargetArray: {
        nlohmann::json array = nlohmann::json::array();
        for (uint32_t i = 0; i < field.Count; ++i) {
            FieldDescriptor element = field;
            element.Offset = field.Offset + static_cast<std::size_t>(i) * field.Size;
            element.Kind = field.Size == 4 ? FieldKind::CodedPointer : FieldKind::Target;
            // TARGET arrays are asserted with JsonUnsignedInt by
            // Object_Target_Array_From_Json; store them unsigned.
            array.push_back(static_cast<uint32_t>(
                Decode_Scalar(block, element, element.Kind, schema, warn, context).get<int64_t>()));
        }
        return array;
    }
    case FieldKind::FixedArray: {
        nlohmann::json array = nlohmann::json::array();
        for (uint32_t i = 0; i < field.Count; ++i) {
            FieldDescriptor element = field;
            element.Offset = field.Offset + static_cast<std::size_t>(i) * field.Size;
            array.push_back(Decode_Scalar(block, element, field.ElementKind, schema, warn, context));
        }
        return array;
    }
    case FieldKind::CodedPointer:
        return Decode_Scalar(block, field, FieldKind::CodedPointer, schema, warn, context);
    case FieldKind::BitfieldGroup: {
        uint32_t bits = static_cast<uint32_t>(LegacyCursor::Read_Unsigned_Little_Endian(block.data(), block.size(), field.Offset, field.Size));
        nlohmann::json group = nlohmann::json::object();
        for (const auto& sub : field.Subfields) {
            uint32_t mask = sub.Width >= 32 ? 0xFFFFFFFFu : ((1u << sub.Width) - 1u);
            uint32_t value = (bits >> sub.BitOffset) & mask;
            if (!sub.EnumTable.empty()) {
                group[sub.JsonName] = Resolve_Enum(schema, sub.EnumTable, value, field, warn, context);
            } else if (sub.Width > 1 && (sub.JsonName == "IsTargettingMode" || sub.JsonName == "NukePieces" ||
                                         sub.JsonName == "Allies" || sub.JsonName == "SpecialRadarFrame" ||
                                         sub.JsonName == "RadarAnimFrame")) {
                // The only multi-bit bitfields NCO serializes as bitset
                // strings (BITFIELD_OF_WIDTH_TO_JSON): index 0 is the LSB.
                std::string bitset_string(sub.Width, '0');
                for (uint32_t bit = 0; bit < sub.Width; ++bit) {
                    bitset_string[static_cast<std::size_t>(sub.Width - 1 - bit)] =
                        (value & (1u << bit)) ? '1' : '0';
                }
                group[sub.JsonName] = bitset_string;
            } else {
                // NCO's BITFIELD_FROM_JSON does j.get<bool>() for every other
                // bitfield, including multi-bit ones like FlashCount.
                group[sub.JsonName] = value != 0;
            }
        }
        return group;
    }
    default:
        return Decode_Scalar(block, field, field.Kind, schema, warn, context);
    }
}

} // namespace

std::string Resolve_Enum_Name(const LegacySchema& schema, const std::string& table_name, int64_t ordinal,
                              uint32_t size, const WarningCallback& warn, const std::string& context)
{
    const EnumTable* table = schema.Find_Enum(table_name);
    if (table != nullptr && !table->ConverterType.empty()) {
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
            if (const auto name = Resolve_Enum_Via_Type_Converter(table->ConverterType, candidate);
                name.has_value()) {
                return *name;
            }
        }
        // Hook unavailable (standalone tests) or ordinal unknown to the
        // converter: fall through to the ByOrdinal table below, which
        // converter-backed tables leave empty, then to the default.
    }
    const auto lookup = [&](int64_t candidate) -> std::optional<std::string> {
        if (table == nullptr) {
            return std::nullopt;
        }
        std::size_t index;
        if (!table->Ordinals.empty()) {
            const auto it = std::lower_bound(table->Ordinals.begin(), table->Ordinals.end(),
                                             static_cast<int32_t>(candidate));
            if (it == table->Ordinals.end() || *it != candidate) {
                return std::nullopt;
            }
            index = static_cast<std::size_t>(it - table->Ordinals.begin());
        } else {
            const int64_t contiguous = candidate - table->FirstOrdinal;
            if (contiguous < 0 || contiguous >= static_cast<int64_t>(table->ByOrdinal.size())) {
                return std::nullopt;
            }
            index = static_cast<std::size_t>(contiguous);
        }
        std::string name = table->ByOrdinal[index];
        if (name.empty()) {
            return std::nullopt;
        }
        if (!table->Prefix.empty() && name.starts_with(table->Prefix)) {
            name = name.substr(table->Prefix.size());
        }
        for (const auto& [from, to] : table->Renames) {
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
             + (table != nullptr ? table->DefaultName : std::string()) + "'");
    }
    return table != nullptr ? table->DefaultName : std::string{};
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
    if (block.empty() || layout.TotalSize == 0) {
        throw LegacyCursorError("Decode_Raw_Block: empty block or layout");
    }
    const std::string context = layout.Name;
    const std::size_t block_size = block.size(); // file framing, not layout.TotalSize
    nlohmann::json out = nlohmann::json::object();
    for (const auto& field : layout.Fields) {
        if (field.Offset + field.Size > layout.TotalSize && field.Kind != FieldKind::CharBuffer
            && field.Kind != FieldKind::TargetArray && field.Kind != FieldKind::FixedArray) {
            // Only reject when the field overruns the schema's known layout;
            // the file's size prefix (trusted by Read_Framed_Object) may
            // legitimately differ by a byte or two.
            if (field.Offset + field.Size > layout.TotalSize + 8) {
                throw LegacyCursorError("Decode_Raw_Block: field '" + field.JsonName + "' overruns "
                                        + layout.Name + " TotalSize");
            }
        }
        if (field.Kind == FieldKind::BitfieldGroup) {
            // Bitfield storage has no JSON name of its own: flatten each
            // subfield as a top-level key, matching NCO's flat
            // BITFIELD_FROM_JSON(field) expectations.
            try {
                const auto group = Decode_Field(block, field, schema, warn, context);
                for (const auto& [name, value] : group.items()) {
                    out[name] = value;
                }
            } catch (const std::exception& e) {
                for (const auto& sub : field.Subfields) {
                    Emit_Default(out, FieldDescriptor{field.Offset, field.Size, FieldKind::Bool, sub.JsonName, "", 0,
                                                      FieldKind::Int32, {}, std::nullopt},
                                 warn, context + " (bitfield decode failed: " + e.what() + ")");
                }
            }
            continue;
        }
        if (field.JsonName.empty()) {
            // Upstream-only field: its bytes are consumed implicitly by the
            // fixed-size raw block; only report it once per class layout use.
            continue;
        }
        try {
            out[field.JsonName] = Decode_Field(block, field, schema, warn, context);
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
    // how many bytes this object occupies. The schema TotalSize is only a
    // cross-check (MouseClass is +1 in the generated schema vs. the fixture).
    int32_t prefix = cursor.Read_Signed_32();
    if (prefix < 0 || prefix > (1 << 20)) {
        throw LegacyCursorError("Read_Framed_Object: implausible size prefix " + std::to_string(prefix)
                                + " for " + layout.Name);
    }
    if (warn && static_cast<std::uint32_t>(prefix) != layout.TotalSize) {
        warn("Read_Framed_Object: size prefix " + std::to_string(prefix) + " != schema TotalSize "
             + std::to_string(layout.TotalSize) + " for " + layout.Name + "; using file framing");
    }
    return cursor.Read_Raw_Block(static_cast<std::size_t>(prefix));
}

nlohmann::json Read_Heap(LegacyCursor& cursor, const ClassLayout& layout,
                         const LegacySchema& schema, const WarningCallback& warn)
{
    int32_t count = cursor.Read_Signed_32();
    if (count < 0) {
        throw LegacyCursorError("Read_Heap: negative count for " + layout.Name);
    }
    nlohmann::json heap = nlohmann::json::object();
    for (int32_t i = 0; i < count; ++i) {
        int32_t index = cursor.Read_Signed_32();
        auto block = Read_Framed_Object(cursor, layout, warn);
        heap[std::to_string(index)] = Decode_Raw_Block(layout, std::span<const std::byte>(block.data(), block.size()), schema, warn);
    }
    return heap;
}

} // namespace LegacySaveParser
