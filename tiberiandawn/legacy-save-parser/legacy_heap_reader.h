#pragma once

#include <functional>
#include <span>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "legacy_cursor.h"
#include "legacy_schema.h"

/**
 * Decodes legacy heap sections into the JSON shape SaveGame_v1 expects
 * (heap -> object by index -> field values, see TFixedIHeapClass::TO_JSON).
 *
 * Legacy framing: int32 count, then per object: int32 heap index, int32
 * size prefix (== ClassLayout.total_size, asserted), raw object bytes
 * including the 4-byte vtable. Field decoding is purely schema-driven and
 * host-ABI independent.
 *
 * Best-effort policy: upstream-only fields are skipped and reported via the
 * warning callback; out-of-range enums and missing current fields fall back
 * to schema defaults and are reported. Structural corruption (truncation,
 * size-prefix mismatch) throws LegacyCursorError.
 */
namespace LegacySaveParser {

using WarningCallback = std::function<void(const std::string&)>;

/**
 * Resolve an upstream enum ordinal to the string form NCO's
 * TdTypeConverter expects: common prefix stripped, patch aliases applied.
 * `size` is the stored byte width (1/2-byte enums may be stored unsigned).
 */
std::string Resolve_Enum_Name(const LegacySchema& schema, const std::string& table_name, int64_t ordinal,
                              uint32_t size, const WarningCallback& warn, const std::string& context);

nlohmann::json Decode_Raw_Block(const ClassLayout& layout, std::span<const std::byte> block,
                                const LegacySchema& schema, const WarningCallback& warn);

std::vector<std::byte> Read_Framed_Object(LegacyCursor& cursor, const ClassLayout& layout,
                          const WarningCallback& warn);

nlohmann::json Read_Heap(LegacyCursor& cursor, const ClassLayout& layout,
                         const LegacySchema& schema, const WarningCallback& warn);

} // namespace LegacySaveParser
