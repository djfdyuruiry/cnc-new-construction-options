#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "legacy_converter.h"

namespace LegacySaveParser {

// Legacy binary saves convert to a v1 document. Change this (and the
// static_assert in savegame_v1_legacy.cpp) when the converter retargets.
constexpr std::string_view LEGACY_TARGET_VERSION = "v1";

// The schema dataset for this build's flavour: Remaster under
// REMASTER_BUILD, TD95 otherwise. Callers must not include both
// generated schema headers.
const LegacySchema& Current_Schema();

// Model that matches SaveGameHeader, for fields a legacy save carries.
// Kept free of game headers so the header read stays standalone-testable;
// SaveGameHeader::From_LegacyHeader adapts it for the game.
struct LegacyHeader {
    std::string Version;
    std::string ScenarioGameType;
    int ScenarioID = 0;
    std::string ScenarioDirection;
    std::string ScenarioVariation;
    std::string PlayerHouseType;
    std::string PlayerActsLikeType;
    std::string PlayerType;
    std::string Description;
};

// Build a header from legacy header info. Every field gets a valid
// default. `scen_dir`/`scen_var` are -1 when only the file header was read
// (the load dialog listing path); the full conversion passes the
// misc-value ordinals.
LegacyHeader Build_Header(const LegacyHeaderInfo& info, int32_t scen_dir, int32_t scen_var,
                          std::string_view version = LEGACY_TARGET_VERSION);

// Header-only read of a legacy binary save: enough for the load dialog to
// list it as a valid save without converting the full game state. Returns
// std::nullopt when the header is unreadable or its SAVEGAME_VERSION does
// not match Current_Schema(). The caller must pass a resolved path (e.g.
// via CDFileClass); the file is read with std::ifstream only.
std::optional<LegacyHeader> Read_Header(const std::string& path);

} // namespace LegacySaveParser
