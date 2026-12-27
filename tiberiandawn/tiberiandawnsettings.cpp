#include "common/miscasm.h"
#include "common/settings.h"

#include "function.h"
#include "options.h"
#include "tiberiandawnsettings.h"

/**
 * Sync in-memory options hotkey state from a rule value. Key binding rules are converter
 * typed and stored as strings in the Options section.
 */
static void Sync_Options_Key_Binding(std::string_view name, const KeyNumType key)
{
    static const auto key_bindings = std::map<std::string_view, KeyNumType OptionsClass::*> {
        { "KeyForceMove1", &OptionsClass::KeyForceMove1 },
        { "KeyForceMove2", &OptionsClass::KeyForceMove2 },
        { "KeyForceAttack1", &OptionsClass::KeyForceAttack1 },
        { "KeyForceAttack2", &OptionsClass::KeyForceAttack2 },
        { "KeySelect1", &OptionsClass::KeySelect1 },
        { "KeySelect2", &OptionsClass::KeySelect2 },
        { "KeyScatter", &OptionsClass::KeyScatter },
        { "KeyStop", &OptionsClass::KeyStop },
        { "KeyGuard", &OptionsClass::KeyGuard },
        { "KeyNext", &OptionsClass::KeyNext },
        { "KeyPrevious", &OptionsClass::KeyPrevious },
        { "KeyFormation", &OptionsClass::KeyFormation },
        { "KeyHome1", &OptionsClass::KeyHome1 },
        { "KeyHome2", &OptionsClass::KeyHome2 },
        { "KeyBase", &OptionsClass::KeyBase },
        { "KeyResign", &OptionsClass::KeyResign },
        { "KeyAlliance", &OptionsClass::KeyAlliance },
        { "KeyBookmark1", &OptionsClass::KeyBookmark1 },
        { "KeyBookmark2", &OptionsClass::KeyBookmark2 },
        { "KeyBookmark3", &OptionsClass::KeyBookmark3 },
        { "KeyBookmark4", &OptionsClass::KeyBookmark4 },
        { "KeySelectView", &OptionsClass::KeySelectView },
        { "KeyRepair", &OptionsClass::KeyRepair },
        { "KeyRepairOn", &OptionsClass::KeyRepairOn },
        { "KeyRepairOff", &OptionsClass::KeyRepairOff },
        { "KeySell", &OptionsClass::KeySell },
        { "KeySellOn", &OptionsClass::KeySellOn },
        { "KeySellOff", &OptionsClass::KeySellOff },
        { "KeyMap", &OptionsClass::KeyMap },
        { "KeySidebarUp", &OptionsClass::KeySidebarUp },
        { "KeySidebarDown", &OptionsClass::KeySidebarDown },
        { "KeyOption1", &OptionsClass::KeyOption1 },
        { "KeyOption2", &OptionsClass::KeyOption2 },
        { "KeyScrollLeft", &OptionsClass::KeyScrollLeft },
        { "KeyScrollRight", &OptionsClass::KeyScrollRight },
        { "KeyScrollUp", &OptionsClass::KeyScrollUp },
        { "KeyScrollDown", &OptionsClass::KeyScrollDown },
        { "KeyQueueMove1", &OptionsClass::KeyQueueMove1 },
        { "KeyQueueMove2", &OptionsClass::KeyQueueMove2 },
        { "KeyTeam1", &OptionsClass::KeyTeam1 },
        { "KeyTeam2", &OptionsClass::KeyTeam2 },
        { "KeyTeam3", &OptionsClass::KeyTeam3 },
        { "KeyTeam4", &OptionsClass::KeyTeam4 },
        { "KeyTeam5", &OptionsClass::KeyTeam5 },
        { "KeyTeam6", &OptionsClass::KeyTeam6 },
        { "KeyTeam7", &OptionsClass::KeyTeam7 },
        { "KeyTeam8", &OptionsClass::KeyTeam8 },
        { "KeyTeam9", &OptionsClass::KeyTeam9 },
        { "KeyTeam10", &OptionsClass::KeyTeam10 },
        { "KeyDeploy", &OptionsClass::KeyDeploy },
        { "KeySelectAllOfType", &OptionsClass::KeySelectAllOfType }
    };

    if (const auto it = key_bindings.find(name); it != key_bindings.end()) {
        Options.*it->second = key;
    }
}

/**
 * Keep in-memory settings state in sync with rule values updated at runtime (e.g. by the
 * settings editor dialog). Without this, the save performed at game exit would write stale
 * in-memory values back over the edited rule values in CONQUER.INI.
 *
 * Rules without in-memory state (Editor, Map, Intro sections and the obfuscated Options
 * special settings) are ignored - their INI values persist as edited and apply on next launch.
 */
static void Sync_Settings_From_Rule(RuleSection& section, const std::string_view name, const RuleValueVariant& value)
{
    const auto& section_name = section.Get_Section_Name();

    if (section_name == "Mouse") {
        if (name == "RawInput") {
            Settings.Mouse.RawInput = std::get<bool>(value);
        } else if (name == "Sensitivity") {
            Settings.Mouse.Sensitivity = std::get<int>(value);
        } else if (name == "ControllerEnabled") {
            Settings.Mouse.ControllerEnabled = std::get<bool>(value);
        } else if (name == "ControllerPointerSpeed") {
            Settings.Mouse.ControllerPointerSpeed = std::get<int>(value);
        } else if (name == "MouseWheelScrolling") {
            Settings.Options.MouseWheelScrolling = std::get<bool>(value);
        }

        // boxing and raw input require the software cursor (kept in sync with load-time behaviour)
        if (Settings.Video.Boxing || Settings.Mouse.RawInput || Settings.Mouse.ControllerEnabled) {
            Settings.Video.HardwareCursor = false;
        }
    } else if (section_name == "Video") {
        /*
        ** Video mode changes cannot be applied while the game is running, updating the
        ** in-memory struct here ensures the edited values persist on save at exit and
        ** are applied on next launch.
        */
        if (name == "VideoWidth") {
            Settings.Video.Width = std::get<int>(value);
        } else if (name == "VideoHeight") {
            Settings.Video.Height = std::get<int>(value);
        } else if (name == "StretchWidth") {
            Settings.Video.StretchWidth = std::get<int>(value);
        } else if (name == "StretchHeight") {
            Settings.Video.StretchHeight = std::get<int>(value);
        } else if (name == "HiResStretch") {
            Settings.Video.HiResStretch = std::get<bool>(value);
        } else if (name == "Windowed") {
            Settings.Video.Windowed = std::get<bool>(value);
        } else if (name == "Boxing") {
            Settings.Video.Boxing = std::get<bool>(value);

            if (Settings.Video.Boxing || Settings.Mouse.RawInput || Settings.Mouse.ControllerEnabled) {
                Settings.Video.HardwareCursor = false;
            }
        } else if (name == "BoxingAspectRatio") {
            Settings.Video.BoxingAspectRatio = std::get<std::string>(value);
        } else if (name == "Display") {
            Settings.Video.Display = std::get<int>(value);
        } else if (name == "FrameLimit") {
            Settings.Video.FrameLimit = std::get<int>(value);
        } else if (name == "HardwareCursor") {
            Settings.Video.HardwareCursor = std::get<bool>(value);
        } else if (name == "DOSMode") {
            Settings.Video.DOSMode = std::get<bool>(value);

            // DOS mode enforces a fixed resolution (kept in sync with load-time behaviour)
            if (Settings.Video.DOSMode) {
                Settings.Video.Width = 320;
                Settings.Video.Height = 200;
            }
        } else if (name == "Scaler") {
            Settings.Video.Scaler = std::get<std::string>(value);
        } else if (name == "VideoDriver") {
            Settings.Video.VideoDriver = std::get<std::string>(value);
        } else if (name == "RenderDriver") {
            Settings.Video.RenderDriver = std::get<std::string>(value);
        } else if (name == "PixelFormat") {
            Settings.Video.PixelFormat = std::get<std::string>(value);
        } else if (name == "InterpolationMode") {
            Settings.Video.InterpolationMode = Bound(std::get<int>(value), 0, 2);
        } else if (name == "ButtonStyle") {
            const auto button_style = std::get<std::string>(value);

            if (button_style == "Gold") {
                Settings.Video.ButtonStyle = 1;
            } else if (button_style == "Classic" || button_style == "DOS") {
                Settings.Video.ButtonStyle = 0;
            } else {
                Settings.Video.ButtonStyle = -1;
            }
        }
    } else if (section_name == "Options") {
        auto apply_settings = false;

        if (name == "GameSpeed") {
            Options.GameSpeed = static_cast<unsigned int>(std::get<int>(value));
        } else if (name == "ScrollRate") {
            Options.ScrollRate = std::get<int>(value);
        } else if (name == "Brightness") {
            Options.Brightness = static_cast<unsigned char>(std::get<int>(value));
            apply_settings = true;
        } else if (name == "Volume") {
            Options.Volume = static_cast<unsigned char>(std::get<int>(value));
            apply_settings = true;
        } else if (name == "ScoreVolume") {
            Options.ScoreVolume = static_cast<unsigned char>(std::get<int>(value));
            apply_settings = true;
        } else if (name == "Contrast") {
            Options.Contrast = static_cast<unsigned char>(std::get<int>(value));
            apply_settings = true;
        } else if (name == "Color") {
            Options.Color = static_cast<unsigned char>(std::get<int>(value));
            apply_settings = true;
        } else if (name == "Tint") {
            Options.Tint = static_cast<unsigned char>(std::get<int>(value));
            apply_settings = true;
        } else if (name == "AutoScroll") {
            Options.AutoScroll = std::get<bool>(value);
        } else if (name == "IsScoreRepeat") {
            Options.IsScoreRepeat = std::get<bool>(value);
            apply_settings = true;
        } else if (name == "IsScoreShuffle") {
            Options.IsScoreShuffle = std::get<bool>(value);
            apply_settings = true;
        } else if (name == "DeathAnnounce") {
            Options.IsDeathAnnounce = std::get<bool>(value);
        } else if (name == "FreeScrolling") {
            Options.IsFreeScroll = std::get<bool>(value);
        } else if (name == "SkipExpansionCdCheck") {
            Options.SkipExpansionCdCheck = std::get<bool>(value);
        } else if (name == "MouseWheelScrolling") {
            Settings.Options.MouseWheelScrolling = std::get<bool>(value);
        } else if (std::holds_alternative<std::string>(value)) {
            // any other Options rule is a hotkey binding stored as a converter typed string
            if (const auto key = TdTypeConverter::Try_Parse<KeyNumType>(std::get<std::string>(value)); key.has_value()) {
                Sync_Options_Key_Binding(name, *key);
            }
        }

        // apply palette/sound changes live, like the in-game options menu does
        if (apply_settings) {
            Options.Set();
        }
    } else if (section_name == TiberianDawnSettings::MultiPlayerSection) {
        if (name == "Handle") {
            const auto& handle = std::get<std::string>(value);

            memset(MPlayerName, 0, sizeof(MPlayerName));
            strncpy(MPlayerName, handle.c_str(), sizeof(MPlayerName) - 1);
        } else if (name == "ScenarioNumber") {
            MPlayerScenarioNumber = std::get<int>(value);
        } else if (name == "BasesOn") {
            MPlayerBases = std::get<bool>(value);
        } else if (name == "TiberiumRegrows") {
            MPlayerTiberium = static_cast<int>(std::get<bool>(value));
        } else if (name == "CratesOn") {
            MPlayerGoodies = static_cast<int>(std::get<bool>(value));
        } else if (name == "CaptureTheFlag") {
            Special.IsCaptureTheFlag = std::get<bool>(value);
        } else if (name == "Color") {
            if (const auto colour = TdTypeConverter::Try_Parse<PlayerColorType>(std::get<std::string>(value)); colour.has_value()) {
                MPlayerPrefColor = static_cast<int>(*colour);
            }
        } else if (name == "Side") {
            if (const auto house = TdTypeConverter::Try_Parse<HousesType>(std::get<std::string>(value)); house.has_value()) {
                MPlayerHouse = *house;
            }
        } else if (name == "MaxScenarioNumber") {
            // rebuild the multiplayer scenario descriptions collection (applies on next launch)
            const auto max_scenario_num = std::get<int>(value);

            MPlayerDescriptions.clear();

            for (auto i = 0; i < max_scenario_num; i++) {
                MPlayerDescriptions.emplace_back(std::make_unique<char[]>(256));
            }
        }
    }
}

void TiberianDawnSettings::Init(SettingsClass& common_settings)
{
    CommonSettings = &common_settings;

    // keep in-memory settings in sync with rule values updated at runtime (e.g. by the
    // settings editor dialog), so they are not reverted by the save at game exit
    common_settings.Get_Sections().Default_Rules_Changed_Handler(
        [](RuleSection& section, const std::string_view name, const RuleValueVariant& value) {
            Sync_Settings_From_Rule(section, name, value);
        }
    );
}

void TiberianDawnSettings::Load_MultiPlayer(INIClass& ini)
{
    CNC_LOGGER_DEBUG("Loading Tiberian Dawn multiplayer settings");

    auto& multiplayer_section = Get_Multiplayer_Section();

    multiplayer_section.With<IniRuleContext>(ini, [&](auto& c) {
        c.Load("Handle").With_Default("Noname")
         .Load("ScenarioNumber").With_Default(0).Then_Set(MPlayerScenarioNumber)
         .Load("BasesOn").With_Default(true).Then_Set(MPlayerBases)
         .Load("TiberiumRegrows").With_Default(true).template Then_Set_With_Type<bool>(MPlayerTiberium)
         .Load("CratesOn").With_Default(false).template Then_Set_With_Type<bool>(MPlayerGoodies)
         .Load("CaptureTheFlag").With_Default(false).template With_Callback<bool>([] (auto ctf) {
             Special.IsCaptureTheFlag = ctf;
         })
         .template Load_With_Converter_Callback<PlayerColorType, TdTypeConverter>(
             "Color", REMAP_GOLD, [] (auto colour) { MPlayerPrefColor = colour; }
         )
         .template Load_With_Converter_Callback<HousesType, TdTypeConverter>(
             "Side", HOUSE_GOOD, [] (auto house) { MPlayerHouse = house; }
         )
        .Load("MaxScenarioNumber")
            .With_Comment("load multiplayer scenarios up to this number, increase to load more")
            .With_Default(500)
            .template With_Callback<int>([] (auto max_scenario_num) {
                // build the multiplayer map descriptions collection
                MPlayerDescriptions.clear();

                for (auto i = 0; i < max_scenario_num; i++) {
                    MPlayerDescriptions.emplace_back(std::make_unique<char[]>(256));
                }
            });
    });

    //	Get the player's last-used Handle
    static constexpr auto max_name_length = std::size(MPlayerName);

    if (multiplayer_section.Get_C_Str("Handle", MPlayerName, std::size(MPlayerName)) >= max_name_length)
    {
        CNC_LOG_WARN(
            "'[MultiPlayer] -> Handle' in {} is too long. Maximum allowed characters: {}",
            IniFileName,
            max_name_length
        );
    }
}

void TiberianDawnSettings::Load(std::string ini_file_name, INIClass& ini)
{
    IniFileName = std::move(ini_file_name);

    // reset state
    CNC_LOGGER_INFO("Loading Tiberian Dawn settings from INI file: {}", IniFileName);

    CommonSettings->Load(IniFileName, ini);

    Get_Common_Sections()["Options"].With<IniRuleContext>(ini, [&](auto& c) {
        c.Load("EnableCashSounds")
         .With_Comment("Enable sounds effects for spending/receiving money")
         .With_Default(true);
    });

    Get_Editor_Section().With<IniRuleContext>(ini, [&](auto& c) {
        c.Load("EnforceObjectOwnableBy")
            .With_Comment("only allow game objects to be assigned a house found in their 'OwnableBy' rule")
            .With_Default(false)
         .template Load_With_Converter<ColorType, TdTypeConverter>("TriggerColor", LTGREEN)
         .template Load_With_Converter<ColorType, TdTypeConverter>("WaypointColor", YELLOW)
         .Load("DisplayObjectSidebarIcons")
            .With_Comment("if an object has a sidebar icon, show that in menus instead of map graphics")
            .With_Default(false);
    });

    Get_Map_Section().With<IniRuleContext>(ini, [&](auto& c) {
        c.Load("PlacementDebugging")
         .With_Comment("dump a placement_debug.txt file every time placement is calculated")
         .With_Default(false);
    });
    Load_MultiPlayer(ini);
}

bool TiberianDawnSettings::Cash_Sounds_Enabled()
{
    return Get_Common_Sections()["Options"].Get<bool>("EnableCashSounds");
}

bool TiberianDawnSettings::Enforce_OwnableBy_In_Editor()
{
    return Get_Editor_Section().Get<bool>("EnforceObjectOwnableBy");
}

ColorType TiberianDawnSettings::Get_Editor_Trigger_Color()
{
    return Get_Editor_Section().Get_With_Converter<ColorType, TdTypeConverter>("TriggerColor");
}

ColorType TiberianDawnSettings::Get_Editor_Waypoint_Color()
{
    return Get_Editor_Section().Get_With_Converter<ColorType, TdTypeConverter>("WaypointColor");
}

bool TiberianDawnSettings::Display_Object_Icons()
{
    return Get_Editor_Section().Get<bool>("DisplayObjectSidebarIcons");
}

bool TiberianDawnSettings::Placement_Debugging_Is_Enabled()
{
    return Get_Map_Section().Get<bool>("PlacementDebugging");
}

void TiberianDawnSettings::Update_MultiPlayer()
{
    CNC_LOGGER_DEBUG("Updating Tiberian Dawn multiplayer settings from globals variables");

    Get_Multiplayer_Section()
        .Set("Handle", MPlayerName)
        .Set("ScenarioNumber", MPlayerScenarioNumber)
        .Set("BasesOn", MPlayerBases)
        .Set("TiberiumRegrows", static_cast<bool>(MPlayerTiberium))
        .Set("CratesOn", static_cast<bool>(MPlayerGoodies))
        .Set("CaptureTheFlag", static_cast<bool>(Special.IsCaptureTheFlag))
        .Set_With_Converter<PlayerColorType, TdTypeConverter>("Color", static_cast<PlayerColorType>(MPlayerPrefColor))
        .Set_With_Converter<HousesType, TdTypeConverter>("Side", MPlayerHouse)
        .Set("MaxScenarioNumber", static_cast<int>(MPlayerDescriptions.size()));
}

void TiberianDawnSettings::Update_Sections()
{
    Update_MultiPlayer();
}

void TiberianDawnSettings::Save(INIClass& ini)
{
    CNC_LOGGER_INFO("Saving Tiberian Dawn settings to INI file: {}", IniFileName);

    Update_Sections();

    CommonSettings->Save(ini);
}

RuleSections& TiberianDawnSettings::Get_Common_Sections()
{
    if (CommonSettings == nullptr) {
        throw std::runtime_error("Attempted to read common settings before TiberianDawnSettings::Init was called");
    }

    return CommonSettings->Get_Sections();
}

RuleSection& TiberianDawnSettings::Get_Editor_Section()
{
    return Get_Common_Sections()[EditorSection];
}

RuleSection& TiberianDawnSettings::Get_Map_Section()
{
    return Get_Common_Sections()[MapPlayerSection];
}

RuleSection& TiberianDawnSettings::Get_Multiplayer_Section()
{
    return Get_Common_Sections()[MultiPlayerSection];
}

TiberianDawnSettings TdSettings;
