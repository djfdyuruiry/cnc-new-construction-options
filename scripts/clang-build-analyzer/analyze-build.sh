#!/usr/bin/env bash
# Analyse Clang -ftime-trace data with ClangBuildAnalyzer.
#
# Ninja Multi-Config layout (all presets use "Ninja Multi-Config"):
#   build/<preset>/<subdir>/CMakeFiles/<target>.dir/<Config>/*.o
#   build/<preset>/<subdir>/CMakeFiles/<target>.dir/<Config>/*.json
#
# Usage (new, config-aware):
#   ./analyze-build.sh <preset> <config> <target> [subdir]
#   ./analyze-build.sh release RelWithDebInfo NCO-TD tiberiandawn
#   ./analyze-build.sh release RelWithDebInfo NCO-RA redalert
#   ./analyze-build.sh release RelWithDebInfo nco-mix tools/mixtool
#
# Usage (legacy, config auto-detected from the target directory):
#   ./analyze-build.sh <preset> <subdir> <target>
#   ./analyze-build.sh tiberian-dawn-debug tiberiandawn NCO-TD
#
# Build first with -ftime-trace (see scripts/profile-build.sh --trace, or
# export VC_CXX_FLAGS="-ftime-trace" before configuring). Clang only.
set -eEuo pipefail

script_path="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT_PATH="$(realpath "${script_path}/../..")"
ANALYZER_PATH="${ROOT_PATH}/.clang-build-analyzer"

function is_config() {
  case "${1}" in
    Debug|Release|RelWithDebInfo|MinSizeRel) return 0 ;;
    *) return 1 ;;
  esac
}

# Echo the first config subdirectory of the target dir containing a .json trace.
function find_trace_config_dir() {
  local target_dir="${1}"
  local config_dir
  for config_dir in "${target_dir}"/*/; do
    if compgen -G "${config_dir}*.json" > /dev/null; then
      printf '%s' "${config_dir%/}"
      return 0
    fi
  done
  return 1
}

function main() {
  if [ "$#" -lt 3 ] || [ "$#" -gt 4 ]; then
    echo "Usage: $0 <preset> <config> <target> [subdir]   # Ninja Multi-Config" >&2
    echo "   or: $0 <preset> <subdir> <target>            # config auto-detected" >&2
    exit 1
  fi

  if ! command -v ClangBuildAnalyzer > /dev/null 2>&1; then
    echo "ERROR: ClangBuildAnalyzer not found in PATH (https://github.com/aras-p/ClangBuildAnalyzer)" >&2
    exit 1
  fi

  local preset config target subdir target_dir config_dir
  if is_config "${2}"; then
    preset="${1}"
    config="${2}"
    target="${3}"
    subdir="${4:-}"
    if [ -n "${subdir}" ]; then
      target_dir="${ROOT_PATH}/build/${preset}/${subdir}/CMakeFiles/${target}.dir/${config}"
    else
      # Auto-discover the subdirectory (e.g. tools/mixtool for nco-mix).
      # Depth 5: build/<preset>/<subdir>/<...>/CMakeFiles/<target>.dir/<config>
      # (tools/mixtool is two levels below the preset directory).
      target_dir="$(find "${ROOT_PATH}/build/${preset}" -maxdepth 5 -type d \
        -path "*/CMakeFiles/${target}.dir/${config}" 2> /dev/null | head -n 1)"
    fi
    if [ -z "${target_dir}" ] || [ ! -d "${target_dir}" ]; then
      echo "ERROR: Build path not found for target '${target}' (preset '${preset}', config '${config}')" >&2
      exit 1
    fi
  else
    preset="${1}"
    subdir="${2}"
    target="${3}"
    target_dir="${ROOT_PATH}/build/${preset}/${subdir}/CMakeFiles/${target}.dir"
    if ! config_dir="$(find_trace_config_dir "${target_dir}")"; then
      echo "ERROR: No -ftime-trace .json files under ${target_dir}" >&2
      echo "Build with -ftime-trace first (scripts/profile-build.sh --trace)." >&2
      exit 1
    fi
    target_dir="${config_dir}"
  fi

  mkdir -p "${ANALYZER_PATH}"

  local bin_file="${ANALYZER_PATH}/${target}.bin"
  local output_file="${ANALYZER_PATH}/clang-build-analyzer_${target}.txt"

  rm -f "${bin_file}" "${output_file}"

  # ClangBuildAnalyzer reads ClangBuildAnalyzer.ini from the working directory.
  pushd "${ANALYZER_PATH}" &> /dev/null
  ClangBuildAnalyzer --all "${target_dir}" "${bin_file}"
  ClangBuildAnalyzer --analyze "${bin_file}" > "${output_file}"
  popd &> /dev/null

  echo "Build Analysis File: ${output_file}"
}

main "$@"
