# Tiberian Dawn JSON Save Game Format

## Overview

This document outlines a new JSON-based save game format for Command & Conquer: Tiberian Dawn. The JSON format provides better versioning support, easier editing of saved games, and more robust handling of defaults.

## Current Binary Save System

The existing system saves games as binary files that record pointer data directly. Key components include:

- Map data (cells, terrain)
- Object instances (houses, units, buildings)
- Game state variables
- Pointer encoding/decoding for compatibility

The game engine uses the concept of 'encoding' and 'decoding' pointers, essentially what this means is:

- During encoding, any member of a class that is a pointer type is replaced with a special type: `TARGET_COMPOSITE`
- It holds the type info as a union that allows mapping a target, mantissa and exponent
- This target is intended to be cast to `TARGET` (an int), so compatible with the storage format for pointers (4 byte int pointing to a memory address)
- The Exponent holds the RTTI type of the pointer (Building, Overlay etc.) and the Mantissa holds the instance ID (enum value)
- When decoding this union is used to determine the type and fetch the current valid pointer address for the instance

The implications of this are:

- Type instance IDs must be present in the game engine for loading a saved game to work as expected (instance IDs are fixed)
- The binary format of a save is directly coupled to the class structure of game types (class can't change)
- `XTypeClass` structures can be different, these are not recorded in the save (but again coupled to enum ID)
- Save games shared between platforms might not be compatible, if storage sizes for C++ types differ between those platforms (binary format is platform specific - x86 WIN32 MSVC for example)

## Proposed JSON Format

```json5
{
  "header": {
    "version": 1,
    "description": "Player's description",
    "scenario_id": 10,
    "player_house": "GDI",
    "difficulty": "normal"
  },
  "map": {
    "dimensions": {
      "width": 256,
      "height": 256
    },
    "cells": [
      {
        "x": 0, "y": 0, "terrain_type": "grass", "occupier_id": null, // ...
      }
    ],
    "layers": [ /* ... */ ]
  },
  "houses": [
    {
      "id": 0,
      "type": "GDI",
      "name": "Player1",
      "credits": 5000,
      "power": 200,
      "units": [ /* references */ ],
      "buildings": [ /* references */ ]
    }
  ],
  "objects": {
    "units": [
      {
        "id": 1,
        "type": "harvester",
        "position": { "x": 100, "y": 200 },
        "health": 80,
        "owner_id": 0,
        "status": "active"
      }
    ],
    "buildings": [
      {
        "id": 2,
        "type": "construction_yard",
        "position": { "x": 50, "y": 60 },
        "health": 100,
        "owner_id": 0
      }
    ]
  },
  "scenario_data": {
    "waypoints": [ /* ... */ ],
    "briefing_text": "...",
    "rules": { /* ... */ },
    "scenario_name": "Mission 1"
  },
  "game_state": {
    "selected_objects": [1, 2],
    "frame_count": 4567,
    "score": { /* ... */ }
  }
}
```

## Key Benefits

1. **Human-Readable**: Easier to edit and understand
2. **Versioning Support**:
   - Version number in header
   - Migration paths between versions
3. **Schema Validation**: Define defaults and required fields
4. **Extensibility**: Easy to add new fields with backward compatibility

## Implementation Plan

### Phase 1: Design & Documentation

- [x] Analyze current save system
- [x] Design JSON schema (above)
- [x] Document migration strategy

### Phase 2: Infrastructure

- [x] Choose JSON library (nlohmann/json available via vcpkg)
- [x] Create JSON schema validation
- [x] Implement default value handling

### Phase 3: Implementation

- [x] Create JSON save/load functions
- [x] Handle binary to JSON migration
- [x] Implement version migration logic
- [x] Update Save_Game/Load_Game functions

## JSON Serialization Example

The nlohmann/json library provides excellent support for arbitrary types through its serialization features. Here's how we can implement JSON serialization for the `AircraftClass`:

See: https://json.nlohmann.me/features/arbitrary_types/

```c++
#include <nlohmann/json.hpp>
using json = nlohmann::json;

class AircraftClass : public FootClass, public FlyClass {
    // ... existing members ...

public:
    // ... existing methods ...

    // JSON serialization methods
    NLOHMANN_JSON_SERIALIZE_ENUM(
        FacingType,
        {FACING_NONE, FACING_NORTHWEST, FACING_NORTH, FACING_NORTHEAST,
         FACING_WEST, FACING_EAST, FACING_SOUTHWEST, FACING_SOUTH, FACING_SOUTHEAST}
    )

    NLOHMANN_JSON_SERIALIZE_ENUM(
        DirType,
        {DIR_NONE, DIR_NORTHWEST, DIR_NORTH, DIR_NORTHEAST,
         DIR_WEST, DIR_EAST, DIR_SOUTHWEST, DIR_SOUTH, DIR_SOUTHEAST}
    )

    // Custom serialization for AircraftClass
    friend void to_json(json& j, const AircraftClass& a) {
        j = json{
            {"type", "aircraft"},
            {"class_id", a.Class->Type},
            {"house", a.Owner()},
            {"position", {a.x_Position(), a.y_Position()}},
            {"altitude", a.Altitude},
            {"health", a.Health()},
            {"facing", a.facing},
            {"secondary_facing", static_cast<int>(a.SecondaryFacing)},
            {"attacks_remaining", a.AttacksRemaining}
        };
    }

    friend void from_json(const json& j, AircraftClass& a) {
        if (j["type"] != "aircraft")
            throw std::runtime_error("Invalid aircraft data");

        a.Class = AircraftTypeClass::As_Reference(static_cast<AircraftType>(j["class_id"].get<int>()));
        // ... set other fields ...
    }
};
```

## Serialization Approach

1. **Enum Serialization**: Use `NLOHMANN_JSON_SERIALIZE_ENUM` for all game enums
2. **Custom Serialization**: Implement `to_json` and `from_json` friends for each class
3. **Type Safety**: Include type fields in JSON to validate during deserialization
4. **Error Handling**: Validate JSON data structure during loading

This approach provides:
- Type safety through the JSON library's automatic conversion
- Extensibility with easy addition of new fields
- Validation capabilities during deserialization

## Legacy Save Parser

Legacy TD95 and Remaster (DLL) binary saves are converted to `SaveGame_v1`
in-process when loaded — there is no separate conversion tool. The parser
lives in `tiberiandawn/legacy-save-parser/` (`LegacySaveParser` namespace)
and is driven by `SaveGame_v1::Load_From_Legacy_File` via
`SaveGameResolver::Load`.

### Entry and flavour selection

- `SaveGameResolver::Load` sniffs the first non-whitespace byte: `{` takes
  the native JSON path (`SaveGame_v1::Load_From_File`); anything else is
  treated as a legacy binary save. The load dialog likewise synthesizes a
  header for legacy files via `SaveGame_v1::Load_Legacy_Header`, so they are
  not listed as "(old)".
- The schema is compile-time selected: `Get_Remaster_Schema()` under
  `REMASTER_BUILD`, otherwise `Get_Td95_Schema()`. Generated datasets
  (`legacy_schema_td95.h` / `legacy_schema_remaster.h`) describe full
  flattened class layouts (base-class fields first), not just leaf headers.
- `Try_Read_Legacy_Header` skips the Remaster `DLLSave` prologue
  (`Legacy_Header_Offset`; `CNC_DLL_API_VERSION` `0x102` is checked in
  `Convert_To_Json`). A save whose header is unreadable, or whose
  `SAVEGAME_VERSION` does not match the selected schema, is refused — this
  cleanly rejects e.g. DOS-era saves, which share the header shape but have
  different class sizes.
- Conversion is read-only: the original binary file is never written.

### Conversion walk

`Convert_To_Json(data, schema, template_doc, warn)` overlays decoded values
onto a `SaveGame_v1::Read_Globals()` template, so the result always has every
key the strict `from_json` implementations require. Unmapped or oversized
fields default with a warning instead of aborting; structural corruption
(truncation, implausible counts, trailing bytes after the misc values)
throws `LegacyCursorError`. The walk follows the upstream `Save_Game` order
and must land exactly on end-of-buffer:

`header` → Theater byte → `MouseClass` → cells → 15 heaps (Houses,
TeamTypes, Teams, Triggers, Aircraft, Anims, Buildings, Bullets, Infantry,
Overlays, Smudges, Templates, Terrains, Units, Factories) → Logic +
`LAYER_COUNT` map layers → `Score` → `Base` → `Save_Misc_Values`.

- **Framing differs from NCO's `heap.h`:** legacy heaps write `count`, then
  per object `idx` + an `int32` size prefix + raw bytes including the vtable
  (NCO writes no size prefix). The file's size prefix is ground truth for the
  block span — `Read_Framed_Object`/`Decode_Raw_Block` trust it and only use
  the schema `total_size` as a cross-check warning, so a known 1-byte
  `MouseClass` schema drift does not abort decoding.
- **`LegacyCursor` is the only byte reader:** little-endian and
  bounds-checked, throwing `LegacyCursorError` on overflow.
- **TARGET re-encoding:** TD95/Remaster use `uint16` TARGETs (12-bit
  mantissa, 4-bit kind) in 4-byte pointer slots (or 2-byte declared fields);
  NCO uses `int` (24-bit mantissa, 8-bit kind). Every decoded TARGET is
  re-encoded as `(kind << 24) | value` (see `Reencode_Target`).
- **Enums** resolve through `TdTypeConverter` first (casting the ordinal to
  the NCO enum type), falling back to the schema's by-ordinal tables for
  `AnimType`/`PlayerColorType`, whose numbering changed.
- `Save_Misc_Values` writes the same fields in TD95 and Remaster, but NCO-only
  fields (`Difficulty`, `CDifficulty`, `TempleIoned`, `AreThingiesEnabled`,
  `Scen.FileName`) are absent and defaulted (with a warning).

### Completion pass

After `Convert_To_Json`, `Load_From_Legacy_File` completes the document
because the live-globals template has empty heaps:

- Each decoded heap object is filled from a default-constructed object of its
  class (`Heap_Slot_Default_Object`), filling only missing keys recursively,
  so NCO-only keys (e.g. `LineCount`, `IsRecentlyCreated`) are present.
- Cells are completed from a default `CellClass` (TD95: derive per-house
  visibility/mapped masks), and TD95 geometry keys are restored from a fresh
  `Read_Globals()` snapshot.
- Transient modes and `IsAutoScroll` are normalised, `Column`/`Buildables`
  are fabricated, and `_vector_size` values are fixed. Setting
  `NCO_DEBUG_DUMP_LEGACY_JSON` dumps the completed document.
- The document then goes through the normal `Load_From_Json` + `Validate()`
  path, and the header is hydrated from the binary file.

### Load path

```mermaid
sequenceDiagram
    autonumber
    actor User as User / load dialog
    participant Resolver as SaveGameResolver
    participant Schema as LegacySchema<br/>(generated dataset)
    participant Converter as LegacySaveParser<br/>Convert_To_Json
    participant Cursor as LegacyCursor
    participant HeapReader as Heap reader<br/>Decode_Raw_Block / Read_Heap
    participant Enums as Resolve_Enum_Name<br/>+ TdTypeConverter hook
    participant SaveV1 as SaveGame_v1
    participant Globals as Live globals<br/>(heap-slot defaults)

    User->>Resolver: Load(path)
    Resolver->>Resolver: sniff first non-whitespace byte
    alt first byte is '{'
        Resolver->>SaveV1: Load_From_File (native JSON path)
        SaveV1-->>Resolver: ok / corrupt
        Resolver-->>User: Hydrate(header, save)
    else binary: legacy save
        Resolver->>Resolver: SaveGame_v1::Load_From_Legacy_File(path)<br/>Resolve_Full_Path, Read_All_Bytes
        Resolver->>Schema: Get_Td95_Schema() or Get_Remaster_Schema()<br/>(#ifdef REMASTER_BUILD)
        Resolver->>Converter: Try_Read_Legacy_Header(data)<br/>Legacy_Header_Offset skips DLL prologue (Remaster)
        alt header unreadable or version != schema.savegame_version
            Resolver-->>User: nullopt (refuse: wrong flavour)
        else version matches
            Resolver->>SaveV1: Read_Globals()
            SaveV1-->>Resolver: template_doc (live-globals JSON)
            Resolver->>Converter: Convert_To_Json(data, schema, template_doc, warn)
            Converter->>Cursor: LegacyCursor(data), seek past header
            opt Remaster build
                Converter->>Cursor: Read_Unsigned_32 == schema.dll_api_version
            end
            Converter->>Converter: re-check header + SAVEGAME_VERSION
            Note over Converter,HeapReader: map, then heaps, then layers,<br/>score, base, misc — all decoded onto the template
            Converter->>Cursor: Read_Unsigned_8 Theater
            Converter->>HeapReader: Read_Framed_Object(MouseClass)<br/>size-prefixed raw block
            HeapReader->>HeapReader: Decode_Raw_Block(layout, block)
            loop each field
                HeapReader->>Cursor: Read_Unsigned_Little_Endian / Read_Signed_Little_Endian (bounds-checked)
                opt enum / bitset field
                    HeapReader->>Enums: Resolve_Enum_Name(schema, name, ordinal)
                    Enums-->>HeapReader: INI-patch alias or by-ordinal name
                end
            end
            HeapReader-->>Converter: decoded MouseClass JSON
            Converter->>Converter: Overlay onto GameMap<br/>(ZoneCell/RadarCell remap, Tiberium arrays padded)
            loop each cell
                Converter->>HeapReader: Read_Framed_Object(CellClass)
                HeapReader-->>Converter: Decode_Raw_Block -> cell JSON
                Converter->>Converter: rebuild Flag bitset, remap cell<br/>number (64->128 wide on TD95), collect trigger trailers
            end
            loop each of the 15 heaps (upstream Save_Game order)
                Converter->>HeapReader: Read_Heap(cursor, layout)
                HeapReader->>Cursor: Read_Signed_32 count, then per object<br/>idx + size prefix
                HeapReader->>HeapReader: Decode_Raw_Block per object
                HeapReader-->>Converter: heap JSON keyed by index
                Converter->>Converter: Overlay_Heap onto template heap
            end
            loop Logic + 3 map layers
                Converter->>Cursor: Read_Layer (count + coded TARGETs)
                Converter->>Converter: Reencode_Target (16-bit to 24-bit)
            end
            Converter->>Converter: Read_Score (fixed 11 x int32)<br/>Read_Base (nodes, StructType/HousesType enums)
            Converter->>Converter: read misc values, default NCO-only<br/>fields (Difficulty, CDifficulty, and others)
            Converter-->>Resolver: ConvertedDocument (doc, header, theater)
            Note over Resolver: completion pass — the template has empty<br/>heaps, so decoded objects are completed from defaults
            loop each heap
                Resolver->>Globals: Heap_Slot_Default_Object for T (heap, zero)
                Globals-->>Resolver: default-constructed object JSON
                Resolver->>Resolver: fill missing keys in decoded objects
            end
            Resolver->>Resolver: complete cells from a default CellClass<br/>(TD95: derive per-house visibility/mapped masks)
            opt TD95 build (MouseClass layout drifts 1 byte)
                Resolver->>SaveV1: Read_Globals() (fresh snapshot)
                SaveV1-->>Resolver: geometry keys restored from live globals
            end
            Resolver->>Resolver: normalise transient modes and IsAutoScroll,<br/>fabricate Column/Buildables, fix _vector_size
            opt NCO_DEBUG_DUMP_LEGACY_JSON set
                Resolver->>Resolver: write completed document to dump path
            end
            Resolver->>SaveV1: Load_From_Json(doc)
            SaveV1->>SaveV1: from_json + Validate()
            SaveV1-->>Resolver: valid / corrupt
            Resolver->>Resolver: Hydrate(Build_Legacy_Header(converted), save)
            Resolver-->>User: SaveGameHeader (header from binary)
        end
    end
```

Key points:

- `LegacyCursor` is the only byte reader: little-endian, bounds-checked
  (`Read_Unsigned_Little_Endian`/`Read_Signed_Little_Endian` take the block size and throw `LegacyCursorError`
  on overflow). `Decode_Raw_Block` trusts the file's size prefix for the
  block span, not `layout.total_size`, so the known MouseClass +1 drift
  does not abort decoding.
- Enum resolution goes through `TdTypeConverter` first (ordinal cast to
  the NCO enum type), falling back to the schema's by-ordinal tables for
  `AnimType`/`PlayerColorType`, whose numbering changed.
- `Load_From_Legacy_File` never writes the legacy file; conversion is read-only and
  the original binary save is left untouched.

## Current Save System Analysis

Based on `tiberiandawn/saveload.cpp`:

1. **Save_Game Process**:
   - Header info (description, scenario, house)
   - Map save (calls DisplayClass::Save → CellClass::Write)
   - Object saves through ArrayOf classes
   - Layer saves (Logic and Map layers)
   - House saves (credits, power, etc.)
   - Miscellaneous variables

2. **Key Classes to Serialize**:
   - `HouseClass`: credits, power, buildings, units
   - `ObjectClass`: base class for all game objects
   - `MapClass`: map dimensions, cells, layers
   - `CellClass`: terrain, occupiers, triggers

3. **Save Order**: The current system saves:
   1. Map first (needed for theater initialization)
   2. Game objects through ArrayOf classes
   3. Logic and map layers
   4. Score, AI base, misc variables

This design provides a foundation for migrating to JSON while maintaining compatibility with existing save files.
