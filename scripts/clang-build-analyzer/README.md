Profile a clang build with [ClangBuildAnalyzer](https://github.com/aras-p/ClangBuildAnalyzer).

## Prerequisites

- `ClangBuildAnalyzer` installed and in `PATH`
- A clang build (all presets use the `Ninja Multi-Config` generator)

## Collecting trace data

Prefer the driver script, which times configure/build separately, passes
`-ftime-trace`, and writes a `.ninja_log` report alongside:

```bash
./scripts/profile-build.sh --clean --trace release RelWithDebInfo 4
```

Or by hand: export `VC_CXX_FLAGS="-ftime-trace"` before configuring, then
build with `cmake --build build/<preset> --config <config>`.

## Analysing

The script understands the Ninja Multi-Config layout
(`CMakeFiles/<target>.dir/<Config>/*.json`):

```bash
# Config-aware (subdir auto-detected if omitted)
./scripts/clang-build-analyzer/analyze-build.sh release RelWithDebInfo NCO-TD tiberiandawn
./scripts/clang-build-analyzer/analyze-build.sh release RelWithDebInfo NCO-RA redalert
./scripts/clang-build-analyzer/analyze-build.sh release RelWithDebInfo nco-mix tools/mixtool

# Legacy form: config auto-detected from the target directory
./scripts/clang-build-analyzer/analyze-build.sh tiberian-dawn-debug tiberiandawn NCO-TD
```

The report is written to `.clang-build-analyzer/clang-build-analyzer_<target>.txt`
(git-ignored). See the `header` section for expensive includes and
`fileParse`/`fileCodegen` for slow translation units.
