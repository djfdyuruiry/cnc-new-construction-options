#include "legacy_header.h"

#include <fstream>
#include <vector>

#ifdef REMASTER_BUILD
#include "legacy_schema_remaster.h"
#else
#include "legacy_schema_td95.h"
#endif

namespace LegacySaveParser {

namespace {

// Map a 1-byte HousesType ordinal to the string form TdTypeConverter expects.
std::string House_Ordinal_To_String(int32_t ordinal)
{
    switch (ordinal) {
    case -1: return "NONE";
    case 0: return "GOODGUY"; // HousesPatchTable alias for HOUSE_GOOD
    case 1: return "BADGUY";  // HousesPatchTable alias for HOUSE_BAD
    case 2: return "NEUTRAL";
    case 3: return "JP";
    case 4: return "MULTI1";
    case 5: return "MULTI2";
    case 6: return "MULTI3";
    case 7: return "MULTI4";
    case 8: return "MULTI5";
    case 9: return "MULTI6";
    default: return "";
    }
}

std::string Scen_Dir_To_String(int32_t ordinal)
{
    switch (ordinal) {
    case -1: return "NONE";
    case 0: return "EAST";
    case 1: return "WEST";
    default: return "";
    }
}

std::string Scen_Var_To_String(int32_t ordinal)
{
    switch (ordinal) {
    case -1: return "NONE";
    case 0: return "A";
    case 1: return "B";
    case 2: return "C";
    case 3: return "D";
    case 5: return "LOSE";
    default: return "";
    }
}

bool Read_All_Bytes(const std::string& path, std::vector<std::byte>& out)
{
    std::ifstream stream(path, std::ios::binary | std::ios::ate);
    if (!stream.good()) {
        return false;
    }
    const auto size = stream.tellg();
    stream.seekg(0, std::ios::beg);
    out.assign(static_cast<std::size_t>(size), std::byte{0});
    stream.read(reinterpret_cast<char*>(out.data()), size);
    return stream.gcount() == size;
}

} // namespace

const LegacySchema& Current_Schema()
{
#ifdef REMASTER_BUILD
    return Get_Remaster_Schema();
#else
    return Get_Td95_Schema();
#endif
}

LegacyHeader Build_Header(const LegacyHeaderInfo& info, int32_t scen_dir, int32_t scen_var,
                          std::string_view version)
{
    LegacyHeader header;
    header.Version = version;
    header.ScenarioGameType = "NORMAL";
    header.ScenarioID = static_cast<int>(info.Scenario);
    header.ScenarioDirection = Scen_Dir_To_String(scen_dir);
    if (header.ScenarioDirection.empty()) {
        header.ScenarioDirection = "NONE";
    }
    header.ScenarioVariation = Scen_Var_To_String(scen_var);
    if (header.ScenarioVariation.empty()) {
        header.ScenarioVariation = "NONE";
    }
    const auto house = House_Ordinal_To_String(info.HouseOrdinal);
    header.PlayerHouseType = house.empty() ? "GOODGUY" : house;
    header.PlayerActsLikeType = header.PlayerHouseType;
    header.PlayerType = info.HouseOrdinal == 1 ? "NOD"
                        : info.HouseOrdinal == 3 ? "JP"
                        : info.HouseOrdinal >= 4 ? "MPLAYER" : "GDI";
    header.Description = info.Description;
    return header;
}

std::optional<LegacyHeader> Read_Header(const std::string& path)
{
    std::vector<std::byte> data;
    if (!Read_All_Bytes(path, data)) {
        return std::nullopt;
    }
    LegacyHeaderInfo info;
    if (!Try_Read_Legacy_Header(data, info) || info.Version != Current_Schema().SaveGameVersion) {
        return std::nullopt;
    }
    return Build_Header(info, -1, -1);
}

} // namespace LegacySaveParser
