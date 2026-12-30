# Legacy Save Schema Generator

Dev-only tooling that generates the checked-in legacy binary save schema
headers used by `tiberiandawn/legacy-save-parser/`:

- `tiberiandawn/legacy-save-parser/legacy_schema_td95.h` - Tiberian Dawn
  (Win95, Watcom 10.6) layouts
- `tiberiandawn/legacy-save-parser/legacy_schema_remaster.h` - C&C
  Remastered Collection DLL layouts

The parser decodes legacy saves by raw memory layout, so the schema must
describe the *source* engine's ABI exactly (flattened, base-class-first
field offsets, sizes, and kinds) - never host `sizeof`/`offsetof`. These
files are generated, not hand-written: do not edit them by hand.

## Quick start

```bash
./tools/td_legacy_save_schema_gen/fetch-and-generate.sh
```

This fetches the pinned upstream checkouts (see below) into a reusable
temp cache and regenerates both headers. Pass `td95` or `remaster` to
regenerate only one, and `--update` to re-fetch the pinned commits
instead of reusing the cache:

```bash
./tools/td_legacy_save_schema_gen/fetch-and-generate.sh td95
./tools/td_legacy_save_schema_gen/fetch-and-generate.sh remaster --update
```

After regenerating, review `git diff` on the two headers and rebuild and
run the legacy tests:

```bash
cmake --build build/tiberian-dawn-debug -j"$(nproc)" --target \
    test_legacy_converter test_legacy_converter_retail \
    test_legacy_converter_remaster test_legacy_heap
ctest --test-dir build/tiberian-dawn-debug -C Debug -R legacy
```

## How it works

`gen_schema.py` is pure text parsing - it runs on any host. It parses
upstream `*.H` headers, models the target 32-bit ABI, and emits a
`LegacySchema` initialiser. Shared base-class field runs are emitted
once as `*_FIELDS` blocks and spliced into derived classes via
`Make_Class_Layout()` in `legacy_schema.h`, so a base field is described
in exactly one place.

Two ABIs are modelled, selected with `--abi`:

| ABI | Source | Packing | Vtable | Enums |
|-----|--------|---------|--------|-------|
| `watcom` (default) | TD95 | `-p1`, no alignment padding | trails the first base class's data | packed to the smallest fitting type |
| `msvc` | Remaster | `/Zp1` | at offset 0 of the most-derived object | 4 bytes unless an explicit underlying type is declared |

The Remaster dataset cannot be derived from the TD95 one: offsets
diverge from the first field (vtable placement, enum widths) and
Remaster interleaves new fields throughout classes such as `HouseClass`.
Each dataset is generated independently from its own upstream headers.

## Pinned sources

`fetch-and-generate.sh` clones the forks under
`github.com/djfdyuruiry` (stable source for the upstream
`electronicarts` archives) at fixed commits:

| Flavour | Repository | Commit |
|---------|------------|--------|
| TD95 | `CnC_Tiberian_Dawn` | `e0d372dc582c053a699114942b984dad0457f9b3` |
| Remaster | `CnC_Remastered_Collection` (`TIBERIANDAWN/` subdir) | `f1f0d42bc2dcd06d5d1df943c6150ab34bf307ae` |

Clones are shallow-fetched by commit into
`${LEGACY_SCHEMA_CACHE_DIR:-${TMPDIR:-/tmp}/nco-legacy-schema-sources}`
and reused across runs. Overrides:

- `LEGACY_SCHEMA_TD95_COMMIT` / `LEGACY_SCHEMA_REMASTER_COMMIT` - pin a
  different commit.
- `LEGACY_SCHEMA_CACHE_DIR` - change the cache location.
- `TD95_SOURCE_DIR` / `REMASTER_SOURCE_DIR` - skip fetching entirely and
  use an existing local checkout (header directory for TD95, the
  `TIBERIANDAWN` subdir for Remaster).

## Validation

Regeneration is only trustworthy after validation:

- `--validate-version` recomputes `SAVEGAME_VERSION` from the generated
  class sizes. Remaster must match `0x1002F8C` exactly. TD95 sums to
  `0x100189C` against the retail fixture's `0x10001897` - a known +5
  (MouseClass +1, BulletClass +4, both source-only fields the shipped
  binary never had); the wrapper reports this as a warning, not a
  failure, and still writes the header.
- Cross-check class sizes against a real fixture byte-walk (see
  `docs/legacy-saves/inventory.md`) and, for the Remaster dataset, an
  MSVC `sizeof` dump on Windows.
- The legacy CTests decode real fixtures end-to-end; they must pass.

## Direct invocation

`gen_schema.py` can also be run by hand against any upstream checkout:

```bash
python3 tools/td_legacy_save_schema_gen/gen_schema.py \
    /path/to/CnC_Tiberian_Dawn \
    tiberiandawn/legacy-save-parser/legacy_schema_td95.h \
    --validate-version 0x1001897

python3 tools/td_legacy_save_schema_gen/gen_schema.py \
    /path/to/CnC_Remastered_Collection/TIBERIANDAWN \
    tiberiandawn/legacy-save-parser/legacy_schema_remaster.h \
    --abi msvc --validate-version 0x1002F8C --dll-api-version 0x102
```

Unsupported constructs (nested types by value, doubles, unions) are
reported as warnings, never guessed at.
