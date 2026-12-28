#pragma once

#include <fstream>
#include <string>

#include "common/json.h"
#include "common/logger.h"

#include "defines.h"

class SaveGameData final
{
public:
    SpecialClass SkirmishSpecial;
    bool SkirmishSuperweaponsEnabled;
    std::vector<std::string> ScenarioScripts;
    nlohmann::json ScenarioRules;

    SaveGameData(SpecialClass skirmish_special,
                 bool skirmish_superweapons_enabled,
                 std::vector<std::string> scenario_scripts,
                 nlohmann::json scenario_rules)
        : SkirmishSpecial(std::move(skirmish_special))
        , SkirmishSuperweaponsEnabled(skirmish_superweapons_enabled)
        , ScenarioScripts(std::move(scenario_scripts))
        , ScenarioRules(std::move(scenario_rules))
    {
    }

     bool Apply_Rules(RulesClass& rules) const;

private:
    static inline const auto& Logger = CncLogger::For(SaveGameData);
};

namespace LegacySaveParser {
struct LegacyHeader;
} // namespace LegacySaveParser

class SaveGameHeader final
{
public:
    // Keep a consistent line seperator, ensuring save files are platform-agnostic.
    // (JSON standard already ensures all text is UTF-8, so we just need to worry about this)
    static constexpr char LINE_SEPERATOR = '\n';

    std::string Version;
    std::string ScenarioGameType;
    int ScenarioID;
    std::string ScenarioDirection;
    std::string ScenarioVariation;
    std::optional<std::string> ScenarioName;
    std::string PlayerHouseType;
    std::string PlayerActsLikeType;
    std::string PlayerType;
    std::string Description;
    std::string ScreenshotBase64;

    static bool From_Stream(std::ifstream& stream, SaveGameHeader& output);
    static bool From_File(const std::string& path, SaveGameHeader& output);
    // Adapt a legacy binary save's header (see LegacySaveParser::Read_Header).
    // Deliberately does NOT use Read_Globals(): that dereferences PlayerPtr,
    // which may be null after Clear_Scenario(). Legacy-only fields get valid
    // defaults (no scenario name, no screenshot).
    static SaveGameHeader From_LegacyHeader(const LegacySaveParser::LegacyHeader& header);

    void Read_Globals();
    void Read_Screenshot_If_Present();
    bool Validate() const;
    bool Write_Globals() const;
    std::optional<std::string> Write_Screenshot_If_Present() const;
    void Set_SaveGameData(SaveGameData data);
    const SaveGameData& Get_SaveGameData() const;

    GameType Parse_Game_Type() const;
    ScenarioDirType Parse_Scenario_Direction() const;
    ScenarioVarType Parse_Scenario_Variation() const;
    HousesType Parse_Player_House_Type() const;
    HousesType Parse_Player_Acts_Like_House_Type() const;
    ScenarioPlayerType Parse_Player_Type() const;

    void Dump_Json(std::string& output) const;

    NLOHMANN_DEFINE_TYPE_INTRUSIVE(
        SaveGameHeader,
        Version,
        ScenarioGameType,
        ScenarioID,
        ScenarioDirection,
        ScenarioVariation,
        ScenarioName,
        PlayerHouseType,
        PlayerActsLikeType,
        PlayerType,
        Description,
        ScreenshotBase64
    )

private:
    static inline const auto& Logger = CncLogger::For(SaveGameHeader);
    std::optional<SaveGameData> SaveData;
};
