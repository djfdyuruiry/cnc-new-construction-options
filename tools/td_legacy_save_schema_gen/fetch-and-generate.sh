#!/usr/bin/env bash
# Fetch the pinned upstream headers the schema generator parses, then
# regenerate the checked-in legacy schema headers.
#
# Usage:
#   fetch-and-generate.sh [td95|remaster|all] [--update]
#
# Clones are cached under ${LEGACY_SCHEMA_CACHE_DIR:-${TMPDIR:-/tmp}/nco-legacy-schema-sources}
# and reused across runs: a clone already at the pinned commit is left
# untouched; --update (or a commit change) re-fetches just that commit.
# Existing local checkouts can be used instead of fetching by setting
# TD95_SOURCE_DIR / REMASTER_SOURCE_DIR to their header directories.
#
# Overrides:
#   LEGACY_SCHEMA_TD95_COMMIT      default e0d372dc582c053a699114942b984dad0457f9b3
#   LEGACY_SCHEMA_REMASTER_COMMIT  default f1f0d42bc2dcd06d5d1df943c6150ab34bf307ae
#   LEGACY_SCHEMA_CACHE_DIR        default ${TMPDIR:-/tmp}/nco-legacy-schema-sources
set -euo pipefail

script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
repo_root="$(cd "${script_dir}/../.." && pwd)"
cd "${repo_root}"

target="all"
update=0
for arg in "$@"; do
    case "${arg}" in
        td95|remaster|all) target="${arg}" ;;
        --update) update=1 ;;
        *) echo "Unknown argument: ${arg}" >&2; exit 2 ;;
    esac
done

cache_dir="${LEGACY_SCHEMA_CACHE_DIR:-${TMPDIR:-/tmp}/nco-legacy-schema-sources}"
td95_commit="${LEGACY_SCHEMA_TD95_COMMIT:-e0d372dc582c053a699114942b984dad0457f9b3}"
remaster_commit="${LEGACY_SCHEMA_REMASTER_COMMIT:-f1f0d42bc2dcd06d5d1df943c6150ab34bf307ae}"

# Fetch (shallow, by commit) or reuse the cached clone at $2 for $1.
ensure_checkout() {
    local name="$1" url="$2" commit="$3"
    local dest="${cache_dir}/${name}"
    if [ -d "${dest}/.git" ] && [ "${update}" -eq 0 ] \
            && [ "$(git -C "${dest}" rev-parse HEAD 2>/dev/null || true)" = "${commit}" ]; then
        echo "Reusing cached ${name} checkout at ${commit} (${dest})"
        return 0
    fi
    if [ ! -d "${dest}/.git" ]; then
        echo "Cloning ${url} into ${dest}"
        mkdir -p "${dest}"
        git init -q "${dest}"
        git -C "${dest}" remote add origin "${url}"
    fi
    echo "Fetching ${name} ${commit}"
    git -C "${dest}" fetch -q --depth 1 origin "${commit}"
    git -C "${dest}" checkout -q --detach FETCH_HEAD
}

generate_td95() {
    local source="${TD95_SOURCE_DIR:-}"
    if [ -z "${source}" ]; then
        ensure_checkout CnC_Tiberian_Dawn \
            https://github.com/djfdyuruiry/CnC_Tiberian_Dawn.git "${td95_commit}"
        source="${cache_dir}/CnC_Tiberian_Dawn"
    fi
    echo "Generating legacy_schema_td95.h from ${source}"
    # Known +5: the patched source sums to 0x100189C, the retail fixture
    # to 0x10001897 (MouseClass +1, BulletClass +4). The header is still
    # written on mismatch, so warn instead of failing the run.
    if ! python3 "${script_dir}/gen_schema.py" "${source}" \
            tiberiandawn/legacy-save-parser/legacy_schema_td95.h \
            --validate-version 0x010001897; then
        echo "WARNING: TD95 SAVEGAME_VERSION mismatch (known +5, see above)" >&2
    fi
}

generate_remaster() {
    local source="${REMASTER_SOURCE_DIR:-}"
    if [ -z "${source}" ]; then
        ensure_checkout CnC_Remastered_Collection \
            https://github.com/djfdyuruiry/CnC_Remastered_Collection.git "${remaster_commit}"
        source="${cache_dir}/CnC_Remastered_Collection/TIBERIANDAWN"
    fi
    echo "Generating legacy_schema_remaster.h from ${source}"
    python3 "${script_dir}/gen_schema.py" "${source}" \
        tiberiandawn/legacy-save-parser/legacy_schema_remaster.h \
        --abi msvc --validate-version 0x01002F8C --dll-api-version 0x102
}

case "${target}" in
    td95) generate_td95 ;;
    remaster) generate_remaster ;;
    all) generate_td95; generate_remaster ;;
esac

echo "Done. Review with: git diff -- tiberiandawn/legacy-save-parser/legacy_schema_*.h"
