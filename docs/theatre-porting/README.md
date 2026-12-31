# Porting a Theatre Between Games

How to add a theatre that exists in one game (the source) to the other game
(the destination) by converting the source game's data files, rather than by
recolouring the destination game's own art.

## How theatres work

A theatre is registered by a single table entry and is otherwise loaded
generically:

- `TheaterType` enum in `defines.h`, with one `THEATERF_*` bit per theatre.
- `Theaters[]` in `const.cpp`: `{Name, Root, Suffix}`. `Name` is what map INI
  files write (`Theater=...`), `Root` is the mix/palette base name
  (`<Root>.MIX`, `<Root>.PAL`), `Suffix` is the shape extension (e.g. `DES`,
  `SNO`, `TEM`).
- On theatre load, `DisplayClass::Init_Theater` caches `<Root>.MIX` first,
  then retrieves `<Root>.PAL` via `MFCD::Retrieve` (which only searches cached
  mixes, so the palette must live inside the theatre mix). Fading and
  translucent tables are then generated from that palette.
- Each shape class loads its own art with `<IniName>.<Suffix>` and a
  theatre-specific gate:
  - `TemplateTypeClass` and `TerrainTypeClass` use a `THEATERF_*` bitmask;
    a shape is only loaded when the theatre's bit is set.
  - `OverlayTypeClass`, `SmudgeTypeClass`, `AnimTypeClass` and
    `BuildingTypeClass` load `<IniName>.<Suffix>` unconditionally for
    theatre-specific entries, so a `.DES`/`.SNO` file must exist for every
    such entry or `MFCD::Retrieve` returns NULL.
  - Tiberian Dawn additionally caches a hi-res icon mix derived from the
    root (`SNOW.MIX` -> `SNOWICNH.MIX`) for theatre-specific sidebar icons.
    Red Alert has no theatre-specific icon mix.

Because of this, porting a theatre is two separate jobs: registering it in
code, and manufacturing a destination-format theatre mix from source art.
The code changes are registration plus, where the source has shape families
the destination lacks, new destination types for those shapes. Do not touch
the generic load paths.

## Code changes

### Registration

1. Append the new theatre to the `TheaterType` enum. Append, never insert:
   existing values are stored in save games and map files, so inserting would
   renumber every theatre after it.
2. Add the matching `THEATERF_*` flag and the `Theaters[]` entry.
3. Flag only the existing templates and terrain types for which converted art
   will be shipped. A template is convertible only when its structure
   (cell count, unique-image count and `Map`) matches the source shape
   exactly; otherwise the shapes are different constructions, not the same
   art in different colours, and flagging it would load the wrong art.
4. Audit for fixed-size theatre-indexed arrays and fixed theatre buffers
   (e.g. remap-table name arrays indexed by `(int)Theater`, `THEATER_BUFFER_SIZE`).
   A new theatre value silently reads out of bounds or fails to cache if
   these are not extended. `assert()` failures in this codebase only log to
   `ASSERT.TXT` and execution continues, so a failed cache surfaces later as
   a NULL dereference.

### Unique source shapes: add destination types

The source game often has whole shape families the destination never had
(e.g. desert-only shores, rivers, brush, boulders, bridges). Dropping them
leaves the new theatre with gaps (no coastlines, no rivers). Instead, add
new destination types for them, backwards compatibly:

1. Append new `TemplateType` values at the end of the enum, before
   `TEMPLATE_COUNT`. Template type numbers are written into map INI
   `MapPack` data and save games, so appending preserves every existing
   value; never insert in the middle.
2. Add one `TemplateTypeClass` definition per new type, flagged with only
   the new theatre's bit, using a fresh `IniName` that cannot collide with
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

Existing destination types that simply have no source counterpart stay
unflagged and never load in the new theatre. Shapes gated by a bool rather
than a mask (overlays, smudges, animations, buildings) need a file for
every theatre-specific entry or `MFCD::Retrieve` returns NULL; where the
source has no counterpart, copy the destination's existing art unchanged
as a fallback.

## Data conversion principle

Do not recolour the destination's existing shapes. Take the source game's
actual shapes for the theatre and re-express them in the destination game.

1. **Audit both games first.** List every shape the destination loads with
   the new suffix (templates and terrain from the `THEATERF_*` masks, plus
   every theatre-specific overlay, smudge, animation and building), and
   every source-only shape family. The new mix must cover the first list,
   and the second list becomes new destination types (above). Source shapes
   that are neither referenced nor given a new type are dropped.
2. **Translate palette indices, not colours.** Shapes store palette indices,
   not RGB. For each source pixel, map its index to the destination palette
   entry with the nearest RGB value (the palettes are 6-bit per channel, so
   plain Euclidean distance works). The destination palette is the source of
   truth: ship it inside the new mix as `<Root>.PAL`, even if it is identical
   to another theatre's palette. Keep special ranges intact where they are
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
   - Keyframe SHPs are LCW-compressed, with delta frames referencing
     keyframes. Decode every frame to raw pixels, remap, and re-encode
     (all-keyframe output is valid and simplest).
   Verify by decoding the output and comparing against the remapped source.
4. **Pack the mix.** Red Alert mixes use encrypted headers, Tiberian Dawn
   mixes use plain headers. Include the palette inside the mix and use the
   destination's suffix for every shape. If the destination caches the
   theatre mix through a fixed-size buffer, either size the buffer above the
   mix's data size or fall back to a self-allocating cache on failure.

## Verification

- The mix contains a shape for every flagged template/terrain, every new
  template type, and every theatre-specific overlay/smudge/animation/
  building; no `MFCD::Retrieve` returns NULL during theatre init.
- New template types are appended only, and the `Init_Heap` allocation
  sequence matches the enum exactly (verify programmatically).
- Load a map whose INI uses the new `Theater=` value and confirm the
  theatre mix and palette load, terrain renders, and no shapes are missing.
- Confirm existing theatres still load (enum values unchanged) and that
  generated fading tables are rebuilt from the new palette.
