#include "legacy_schema.h"

namespace LegacySave {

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

} // namespace LegacySave
