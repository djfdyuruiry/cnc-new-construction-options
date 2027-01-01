# Porting a Theater Between Games

How to add a theater that exists in one game (the source) to the other game
(the destination) by converting the source game's data files, rather than by
recolouring the destination game's own art.

## How theaters work

A theater is registered by a single table entry and is otherwise loaded
generically:

- `TheaterType` enum in `defines.h`, with one `THEATERF_*` bit per theater.
- `Theaters[]` in `const.cpp`: `{Name, Root, Suffix}`. `Name` is what map INI
  files write (`Theater=...`), `Root` is the mix/palette base name
  (`<Root>.MIX`, `<Root>.PAL`), `Suffix` is the shape extension (e.g. `DES`,
  `SNO`, `TEM`).
- On theater load, `DisplayClass::Init_Theater` caches `<Root>.MIX` first,
  then retrieves `<Root>.PAL` via `MFCD::Retrieve` (which only searches cached
  mixes, so the palette must live inside the theater mix). Fading and
  translucent tables are then generated from that palette.
- Each shape class loads its own art with `<IniName>.<Suffix>` and a
  theater-specific gate:
  - `TemplateTypeClass` and `TerrainTypeClass` use a `THEATERF_*` bitmask;
    a shape is only loaded when the theater's bit is set.
  - `OverlayTypeClass`, `SmudgeTypeClass`, `AnimTypeClass` and
    `BuildingTypeClass` load `<IniName>.<Suffix>` unconditionally for
    theater-specific entries, so a `.DES`/`.SNO` file must exist for every
    such entry or `MFCD::Retrieve` returns NULL.
  - Tiberian Dawn additionally caches a hi-res icon mix derived from the
    root (`SNOW.MIX` -> `SNOWICNH.MIX`) for theater-specific sidebar icons.
    Red Alert has no theater-specific icon mix.

Because of this, porting a theater is two separate jobs: registering it in
code, and manufacturing a destination-format theater mix from source art.
The code changes are registration plus, where the source has shape families
the destination lacks, new destination types for those shapes. Do not touch
the generic load paths.

## Code changes

### Registration

1. Append the new theater to the `TheaterType` enum. Append, never insert:
   existing values are stored in save games and map files, so inserting would
   renumber every theater after it.
2. Add the matching `THEATERF_*` flag and the `Theaters[]` entry.
3. Flag only the existing templates and terrain types for which converted art
   will be shipped. A template is convertible only when its structure
   (cell count, unique-image count and `Map`) matches the source shape
   exactly; otherwise the shapes are different constructions, not the same
   art in different colours, and flagging it would load the wrong art.
4. Audit for fixed-size theater-indexed arrays and fixed theater buffers
   (e.g. remap-table name arrays indexed by `(int)Theater`, `THEATER_BUFFER_SIZE`).
   A new theater value silently reads out of bounds or fails to cache if
   these are not extended. `assert()` failures in this codebase only log to
   `ASSERT.TXT` and execution continues, so a failed cache surfaces later as
   a NULL dereference.

### Unique source shapes: add destination types

The source game often has whole shape families the destination never had
(e.g. desert-only shores, rivers, brush, boulders, bridges). Dropping them
leaves the new theater with gaps (no coastlines, no rivers). Instead, add
new destination types for them, backwards compatibly:

1. Append new `TemplateType` values at the end of the enum, before
   `TEMPLATE_COUNT`. Template type numbers are written into map INI
   `MapPack` data and save games, so appending preserves every existing
   value; never insert in the middle.
2. Add one `TemplateTypeClass` definition per new type, flagged with only
   the new theater's bit, using a fresh `IniName` that cannot collide with
   an existing one (prefix the source name, e.g. `SH19` -> `DSH19`).
3. Allocate them in `TemplateTypeClass::Init_Heap` in exact enum order:
   the heap allocation index doubles as the type number, so order is
   load-bearing. Verify programmatically that the full allocation sequence
   (including the `_Watcom_Ugh_Hack` split) matches the enum.
4. The new types need destination-format icon sets (see below). Their land
   behaviour comes from the destination's per-cell `ColorMap`, not from a
   constructor land parameter, so synthesise it from the source template's
   `Land`/`AltLand` and slope table: a cell whose unique image is listed in
   the slope table uses `AltLand`, all other cells use `Land`, mapped to
   the destination's control-colour indices.

### Terrain types: same pattern

Terrain-only source shapes (trees, rocks) follow the same rules, with two
differences: terrain art is a keyframe SHP, not an icon set, so it goes
through the decode/remap/re-encode path; and the destination's
`TerrainTypeClass` constructor takes an occupy/overlap `_List` pair, so copy
those lists verbatim from the source type rather than re-deriving them.
Append `TERRAIN_*` values before `TERRAIN_COUNT` and allocate them in
`Init_Heap` in exact enum order. A terrain type that is not flagged for the
new theater simply never gets loaded, which is why the editor shows only
the flagged types (e.g. one tree) until the rest are added.
Existing destination types that simply have no source counterpart stay
unflagged and never load in the new theater. Shapes gated by a bool rather
than a mask (overlays, smudges, animations, buildings) need a file for
every theater-specific entry or `MFCD::Retrieve` returns NULL; where the
source has no counterpart, copy the destination's existing art unchanged
as a fallback.

## Data conversion principle

Do not recolour the destination's existing shapes. Take the source game's
actual shapes for the theater and re-express them in the destination game.

1. **Audit both games first.** List every shape the destination loads with
   the new suffix (templates and terrain from the `THEATERF_*` masks, plus
   every theater-specific overlay, smudge, animation and building), and
   every source-only shape family. The new mix must cover the first list,
   and the second list becomes new destination types (above). Source shapes
   that are neither referenced nor given a new type are dropped.
2. **Translate palette indices, not colours.** Shapes store palette indices,
   not RGB. For each source pixel, map its index to the destination palette
   entry with the nearest RGB value (the palettes are 6-bit per channel, so
   plain Euclidean distance works). The destination palette is the source of
   truth: ship it inside the new mix as `<Root>.PAL`, even if it is identical
   to another theater's palette. Keep special ranges intact where they are
   structural rather than artistic: index 0 (transparency), the system
   colours, the water cycle range, and player-remap ranges must not be
   remapped through nearest-colour, or animation and unit colours break.
3. **Re-pack into destination containers.** Pixel data alone is not enough;
   the file format differs between games:
   - Icon sets store deduplicated unique 24x24 images plus a `Map` table
     (cell -> unique image) and a `TransFlag` table (per unique image).
     The header layout differs (Tiberian Dawn: 32 bytes, icons at offset 32;
     Red Alert: 40 bytes with `MapWidth`/`MapHeight`/`ColorMap`, icons at
     offset 40). Recompute all offsets and the size field. For existing
     templates, copy the destination's header and trailer verbatim and
     replace only the pixel region; for new types, synthesise the header
     and `ColorMap` from the source template's dimensions, land and slope
     data.
   - In a synthesized header, the first two fields are the pixel size of
     one unique image and are always 24, 24; the map dimensions belong in
     the separate `MapWidth`/`MapHeight` pair. Writing the map dimensions
     into the pixel-size fields does not crash: the renderer then draws
     each image at the wrong stride and the art looks like random fragments.
     Verify the header fields of generated files against a known-good
     destination file before packing.
   - Keyframe SHPs are LCW-compressed, with delta frames referencing
     keyframes. Decode every frame to raw pixels, remap, and re-encode
     (all-keyframe output is valid and simplest).
   Verify by decoding the output and comparing against the remapped source.
4. **Pack the mix.** Red Alert mixes use encrypted headers, Tiberian Dawn
   mixes use plain headers. Include the palette inside the mix and use the
   destination's suffix for every shape. If the destination caches the
   theater mix through a fixed-size buffer, either size the buffer above the
   mix's data size or fall back to a self-allocating cache on failure.

## Hi-res cameo mixes (Tiberian Dawn only)

The hi-res cameo mix (`<Root>ICNH.MIX`) holds 64x48 single-frame cameos for
buildable types, one per type, named `<CameoName>ICNH.<Suffix>`. The same
basenames appear in every theater's mix; winter and temperate are
byte-identical, so a new theater whose palette matches winter's can reuse
winter's cameos renamed to the new suffix (the same palette-identical
fallback as the theater mix). Civilian houses have no cameo in any theater
and fall back to the theater shape.

English only for now: only the English `SNOWICNH.MIX` is generated (by
`tools/td_snow_icnh/generate_snow_icnh.py`).
## Scenario editor entry

The editor is not entered through a scenario, so its entry path needs
checking separately from normal game starts:

- `Debug_Map` is tested once before the main-menu loop. If a menu entry
  sets it, the default-scenario selection must be made again after the
  loop exits, or the scenario load runs with an empty scenario name.
- The placeable-object list is built from types that currently have image
  data (`Prep_For_Add` skips types whose `ImageData` is NULL), rebuilt on
  scenario load and when the placement dialog opens. Changing theater in
  the scenario dialog re-initialises the type classes but does not rebuild
  the list, so previews can lag one theater behind until the dialog is
  reopened.
- Editor previews use the same stamp renderer as the map, so a malformed
  icon-set header shows up there first, as garbage art rather than a crash.

## Verification

- The mix contains a shape for every flagged template/terrain, every new
  template type, and every theater-specific overlay/smudge/animation/
  building; no `MFCD::Retrieve` returns NULL during theater init.
- New template types are appended only, and the `Init_Heap` allocation
  sequence matches the enum exactly (verify programmatically).
- Load a map whose INI uses the new `Theater=` value and confirm the
  theater mix and palette load, terrain renders, and no shapes are missing.
- Confirm existing theaters still load (enum values unchanged) and that
  generated fading tables are rebuilt from the new palette.
