#include "legacy_schema.h"

namespace LegacySaveParser {

const EnumTable* LegacySchema::Find_Enum(const std::string& name) const
{
    for (const auto& table : enums) {
        if (table.name == name) {
            return &table;
        }
    }
    return nullptr;
}

const ClassLayout* LegacySchema::Find_Class(const std::string& name) const
{
    for (const auto& layout : classes) {
        if (layout.name == name) {
            return &layout;
        }
    }
    return nullptr;
}

#ifndef LEGACY_SAVE_PARSER_HAS_TYPE_CONVERTER
// Standalone decoder builds (tests) have no game headers to cast through;
// Resolve_Enum_Name falls back to the schema's by_ordinal tables instead.
std::optional<std::string> Resolve_Enum_Via_Type_Converter(std::string_view, int64_t)
{
    return std::nullopt;
}
#endif

} // namespace LegacySaveParser
