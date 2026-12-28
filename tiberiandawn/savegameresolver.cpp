#include <fstream>
#include <ranges>
#include <vector>

#include "function.h"
#include "savegame_v1.h"
#include "savegameresolver.h"

#include "legacy-save-parser/legacy_header.h"

//The implementation of the current save game version
#define CURRENT_SAVE_CLASS SaveGame_v1
#define CURRENT_SAVE_CLASS_NAME NAMEOF(SaveGame_v1)

const std::string_view& SaveGameResolver::Current_Save_Version = CURRENT_SAVE_CLASS::Version_Name;
const std::vector<std::string_view> SaveGameResolver::Supported_Save_Versions = std::vector {
    CURRENT_SAVE_CLASS::Version_Name
};

bool SaveGameResolver::Save(CDFileClass& file, const char* description)
{
    std::string error_message;

    try {
        // build header
        SaveGameHeader header;

        header.Version = Current_Save_Version;
        header.Description = description;
        header.Read_Globals();
#ifndef REMASTER_BUILD
        header.Read_Screenshot_If_Present();
#else
        header.ScreenshotBase64.clear();
#endif

        // build save
        CURRENT_SAVE_CLASS save;

        save.Read_Globals();

        return save.To_File(file, header);
    } catch (const CncJsonException& e) {
        error_message = e.what();
    } catch (const nlohmann::json::exception& e) {
        error_message = e.what();
    } catch (const std::invalid_argument& e) {
        error_message = e.what();
    }

    CNC_LOG_ERROR("Error reading game state into {} instance: {}", CURRENT_SAVE_CLASS_NAME, error_message);
    return false;
}

namespace {

std::optional<std::string> Resolve_Full_Path(const std::string& path)
{
    CDFileClass file(path.c_str());
    if (!file.Is_Available() || !file.Open(READ)) {
        CNC_LOG_ERROR("Failed to open save game file: {}", path);
        file.Close();
        return std::nullopt;
    }
    std::string full_path = file.File_Name();
    file.Close();
    return full_path;
}

std::optional<char> First_Non_Whitespace_Byte(const std::string& full_path)
{
    std::ifstream stream(full_path, std::ios::binary);
    if (!stream.good()) {
        return std::nullopt;
    }
    char byte = 0;
    while (stream.get(byte)) {
        if (byte != ' ' && byte != '\t' && byte != '\r' && byte != '\n') {
            return byte;
        }
    }
    return std::nullopt;
}

} // namespace

std::optional<SaveGameHeader> SaveGameResolver::Load_Header(const std::string& path)
{
    const auto full_path = Resolve_Full_Path(path);
    if (!full_path.has_value()) {
        return std::nullopt;
    }

    // Dispatch on the first non-whitespace byte, mirroring Load(): '{' is a
    // JSON save (header + supported-version check); anything else is a
    // legacy binary save, whose header-only read is version-independent
    // (see LegacySaveParser::Read_Header). A corrupt JSON file no longer
    // falls through into a legacy read attempt.
    if (const auto first_byte = First_Non_Whitespace_Byte(*full_path);
        first_byte.has_value() && *first_byte == '{') {
        SaveGameHeader header;
        if (SaveGameHeader::From_File(path, header)) {
            if (std::ranges::contains(Supported_Save_Versions, header.Version)) {
                return header;
            }
            CNC_LOGGER_ERROR("Save game version '{}' is unsupported, file path: {}", header.Version, path);
        }
        return std::nullopt;
    }

    if (const auto legacy_header = LegacySaveParser::Read_Header(*full_path)) {
        return SaveGameHeader::From_LegacyHeader(*legacy_header);
    }
    return std::nullopt;
}

std::optional<SaveGameHeader> SaveGameResolver::Load(const std::string& path)
{
    const auto full_path = Resolve_Full_Path(path);
    if (!full_path.has_value()) {
        return std::nullopt;
    }

    const auto first_byte = First_Non_Whitespace_Byte(*full_path);
    if (first_byte.has_value() && *first_byte == '{') {
        SaveGameHeader header;
        if (!SaveGameHeader::From_File(path, header)) {
            return std::nullopt;
        }
        if (header.Version == SaveGame_v1::Version_Name) {
            CNC_LOGGER_INFO("Loading save game version '{}' from file: {}", SaveGame_v1::Version_Name, path);
            if (SaveGame_v1 save; save.Load_From_File(path)) {
                return save.Hydrate(header);
            }
        } else {
            CNC_LOGGER_ERROR("Save game version '{}' is unsupported, file path: {}", header.Version, path);
        }
        return std::nullopt;
    }

    // Binary file: treat as a legacy save (TD95 in the standalone build,
    // Remaster DLL save in the Remaster build) and auto-convert it.
    CNC_LOGGER_INFO("Non-JSON save game file detected, attempting legacy conversion: {}", path);
    SaveGame_v1 save;
    return save.Load_From_Legacy_File(path);
}
