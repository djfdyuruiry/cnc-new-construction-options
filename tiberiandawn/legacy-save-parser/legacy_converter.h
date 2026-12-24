#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "legacy_cursor.h"
#include "legacy_heap_reader.h"
#include "legacy_schema.h"

namespace LegacySaveParser {

constexpr std::size_t LEGACY_DESCRIP_MAX = 44;
constexpr std::size_t MOVIE_BUFFER_SIZE = 512; // _MAX_FNAME + _MAX_EXT in the TD95 build
constexpr std::size_t WAYPOINT_COUNT = 28;     // WAYPT_COUNT
constexpr std::size_t VIEW_COUNT = 4;

struct LegacyHeaderInfo {
    std::string description;      // NUL/CR/LF-trimmed
    std::uint32_t scenario = 0;   // scenario number from the file header
    std::int32_t house_ordinal = 0; // 1-byte HousesType ordinal (0=GOOD, 1=BAD, ...)
    std::uint32_t version = 0;    // SAVEGAME_VERSION as stored in the file
};

/** Parse only the 53-byte file header. Returns false on truncation. */
bool Try_Read_Legacy_Header(std::span<const std::byte> data, LegacyHeaderInfo& out);

struct ConvertedDocument {
    nlohmann::json doc;          // complete SaveGame_v1-shaped document (template overlaid)
    LegacyHeaderInfo header;
    std::int32_t scen_dir = 0;   // signed-char ScenarioDirType ordinal from misc values
    std::int32_t scen_var = 0;   // signed-char ScenarioVarType ordinal from misc values
    std::uint8_t theater = 0;    // TheaterType ordinal byte preceding the Mouse block
};

/**
 * Convert a complete legacy binary save into a SaveGame_v1-shaped JSON
 * document. In REMASTER_BUILD this is a Remaster Collection DLL save
 * (DLLSave prologue + TD95-identical body); otherwise a TD95 Win95 save.
 *
 * The document is built by overlaying decoded legacy values onto
 * `template_doc` (a serialization of current live globals, e.g. from
 * SaveGame_v1::Read_Globals()). Fields the legacy format does not carry keep
 * their template defaults, which guarantees the result has every key the
 * strict FROM_JSON implementations require. Structural corruption (truncation,
 * implausible counts, wrong trailing bytes) throws LegacyCursorError;
 * unmapped field-level values are reported via `warn` and defaulted.
 *
 * Heap sections are read in upstream Save_Game order. The walk must land
 * exactly on end-of-buffer; a mismatch throws rather than silently
 * accepting a misaligned parse.
 */
ConvertedDocument Convert_To_Json(std::span<const std::byte> data, const LegacySchema& schema,
                                  const nlohmann::json& template_doc, const WarningCallback& warn);

} // namespace LegacySaveParser
