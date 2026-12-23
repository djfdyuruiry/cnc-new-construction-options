#include "function.h"

#include "legacy_schema.h"
#include "typeconverter.h"

// Game-build implementation of the legacy parser's enum hook. Legacy
// ordinals that are ordinal-identical to an NCO enum type are cast to
// that type and resolved through TdTypeConverter::Get_Type_Map, which
// applies the same prefix stripping and INI patch aliases (GOODGUY,
// GTWR, ...) as the rest of the game. The type map is queried directly
// rather than via TdTypeConverter::To_String, because To_String silently
// substitutes the first valid value for unknown ordinals; here an
// unknown ordinal must stay detectable so the caller can warn/default.
//
// Quirky enums are deliberately absent: AnimType (NCO inserted 14 rot
// animations before ANIM_SMOKE_M) and PlayerColorType (renumbered) keep
// by_ordinal tables in the generated schema, resolved before this hook
// is consulted.
namespace LegacySaveParser {
namespace {

template<class T>
std::optional<std::string> Convert_Via_Type_Converter(int64_t ordinal)
{
    const auto value = static_cast<T>(ordinal);
    if (static_cast<int64_t>(value) != ordinal) {
        return std::nullopt; // cast wrapped past the enum's range
    }
    return TdTypeConverter::Get_Type_Map<T>()[value];
}

#define TRY_CONVERTER(TYPE, NAME) \
    if (converter_type == NAME) { \
        return Convert_Via_Type_Converter<TYPE>(ordinal); \
    }

} // namespace

std::optional<std::string> Resolve_Enum_Via_Type_Converter(std::string_view converter_type, int64_t ordinal)
{
    TRY_CONVERTER(AircraftType, "AircraftType")
    TRY_CONVERTER(ArmorType, "ArmorType")
    TRY_CONVERTER(BSizeType, "BSizeType")
    TRY_CONVERTER(BStateType, "BStateType")
    TRY_CONVERTER(BulletType, "BulletType")
    TRY_CONVERTER(CloakType, "CloakType")
    TRY_CONVERTER(DirType, "DirType")
    TRY_CONVERTER(DoorClass::DoorStateType, "DoorClass::DoorStateType")
    TRY_CONVERTER(DoType, "DoType")
    TRY_CONVERTER(EventType, "EventType")
    TRY_CONVERTER(FacingType, "FacingType")
    TRY_CONVERTER(HousesType, "HousesType")
    TRY_CONVERTER(InfantryType, "InfantryType")
    TRY_CONVERTER(LandType, "LandType")
    TRY_CONVERTER(MPHType, "MPHType")
    TRY_CONVERTER(MissionType, "MissionType")
    TRY_CONVERTER(MouseType, "MouseType")
    TRY_CONVERTER(OverlayType, "OverlayType")
    TRY_CONVERTER(RTTIType, "RTTIType")
    TRY_CONVERTER(RadioMessageType, "RadioMessageType")
    TRY_CONVERTER(SmudgeType, "SmudgeType")
    TRY_CONVERTER(SourceType, "SourceType")
    TRY_CONVERTER(SpeedType, "SpeedType")
    TRY_CONVERTER(StructType, "StructType")
    TRY_CONVERTER(TeamMissionType, "TeamMissionType")
    TRY_CONVERTER(TemplateType, "TemplateType")
    TRY_CONVERTER(TerrainType, "TerrainType")
    TRY_CONVERTER(TheaterType, "TheaterType")
    TRY_CONVERTER(TriggerClass::ActionType, "TriggerClass::ActionType")
    TRY_CONVERTER(TriggerClass::PersistantType, "TriggerClass::PersistantType")
    TRY_CONVERTER(UnitType, "UnitType")
    TRY_CONVERTER(VocType, "VocType")
    TRY_CONVERTER(VoxType, "VoxType")
    TRY_CONVERTER(WarheadType, "WarheadType")
    TRY_CONVERTER(WeaponType, "WeaponType")
    return std::nullopt;
}

} // namespace LegacySaveParser
