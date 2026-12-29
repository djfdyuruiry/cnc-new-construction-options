#!/usr/bin/env bash
# shellcheck source-path=SCRIPTDIR
# Cold/warm build profiler: configure and build separately (timed), then
# report on .ninja_log and, with --trace, on ClangBuildAnalyzer output.
#
# Usage:
#   ./scripts/profile-build.sh [--clean] [--trace] [preset] [config] [jobs]
#   ./scripts/profile-build.sh --clean --trace release RelWithDebInfo 4
#
# Defaults: preset=release config=RelWithDebInfo jobs=4
# Reports land in .clang-build-analyzer/profiling/<preset>-<config>-j<jobs>-<timestamp>/
# (git-ignored). The build itself uses Ninja Multi-Config presets, so the
# build directory is build/<preset> and objects live under
# <target>.dir/<config>/.
set -eEuo pipefail

script_path="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
. "${script_path}/lib/vars.sh"
. "${script_path}/lib/functions.sh"

function now_ms() {
  date +%s%3N
}

function elapsed_s() {
  local start_ms="${1}" end_ms="${2}"
  awk -v s="${start_ms}" -v e="${end_ms}" 'BEGIN { printf "%.1f", (e - s) / 1000 }'
}

# Run a phase, timing it into phase timings; propagate failure.
function run_timed() {
  local label="${1}"; shift
  local start_ms end_ms status=0
  log_info "Phase: %s -- %s" "${label}" "$*"
  start_ms="$(now_ms)"
  # Capture the command's status explicitly: returning the status of the
  # PHASE_TIMINGS append below would mask a failed phase.
  "$@" || status=$?
  end_ms="$(now_ms)"
  PHASE_TIMINGS+=("${label}=$(elapsed_s "${start_ms}" "${end_ms}")s")
  return "${status}"
}

function main() {
  local clean=false trace=false
  local preset="release" config="RelWithDebInfo" jobs="4"

  while [ "$#" -gt 0 ]; do
    case "${1}" in
      --clean) clean=true; shift ;;
      --trace) trace=true; shift ;;
      -h|--help) sed -n '2,15p' "${BASH_SOURCE[0]}"; exit 0 ;;
      -*) log_error "Unknown option: %s" "${1}"; exit 1 ;;
      *) preset="${1}"; shift ;;
    esac
    # Positional values are only consumed after the flags have been seen.
    if [ "$#" -gt 0 ] && [[ "${1}" =~ ^(Debug|Release|RelWithDebInfo|MinSizeRel)$ ]]; then
      config="${1}"; shift
    fi
    if [ "$#" -gt 0 ] && [[ "${1}" =~ ^[0-9]+$ ]]; then
      jobs="${1}"; shift
    fi
  done

  # Match 1.build.sh / CI: clang + ninja, flags split on ';' by CMake.
  export CC="clang"
  export CXX="clang++"
  export CMAKE_MAKE_PROGRAM="ninja"
  export VC_CXX_FLAGS="${VC_CXX_FLAGS:-"-w;-Wwrite-strings;-Werror=write-strings"}"
  if [ "${trace}" == "true" ]; then
    case ";${VC_CXX_FLAGS};" in
      *";-ftime-trace;"*) ;;
      *) VC_CXX_FLAGS="${VC_CXX_FLAGS};-ftime-trace" ;;
    esac
    log_info "Tracing enabled (VC_CXX_FLAGS=%s); requires a clang build." "${VC_CXX_FLAGS}"
  fi

  local build_dir="${build_path}/${preset}"
  if [ "${clean}" == "true" ]; then
    log_warning "Removing build directory: %s" "${build_dir}"
    rm -rf "${build_dir}"
  fi

  local timestamp report_dir
  timestamp="$(date +%Y%m%d-%H%M%S)"
  report_dir="${repo_path}/.clang-build-analyzer/profiling/${preset}-${config}-j${jobs}-${timestamp}"
  mkdir -p "${report_dir}"

  PHASE_TIMINGS=()

  pushd_silent "${repo_path}"

  run_timed "vcpkg-init" "${scripts_bin_path}/vcpkg" --init
  run_timed "configure" cmake --preset "${preset}"
  # Build directly (not --workflow) so compile/link timing is isolated from tests.
  # Tolerate failure here so the ninja-log report is still produced.
  local build_status=0
  run_timed "build" cmake --build "${build_dir}" --config "${config}" -j "${jobs}" || build_status=$?

  popd_silent

  local ninja_log="${build_dir}/.ninja_log"
  if [ -f "${ninja_log}" ]; then
    python3 "${scripts_path}/analyze-ninja-log.py" "${ninja_log}" \
      --build-dir "${build_dir}" --top 30 \
      --json "${report_dir}/ninja-log.json" \
      > "${report_dir}/ninja-log.txt"
    log_info "Ninja log report: %s" "${report_dir}/ninja-log.txt"
  else
    log_warning ".ninja_log not found at %s" "${ninja_log}"
  fi

  if [ "${trace}" == "true" ] && command -v ClangBuildAnalyzer > /dev/null 2>&1; then
    # Targets that dominate compile time; subdir auto-detected when omitted.
    for target in NCO-TD NCO-RA nco-mix; do
      if "${scripts_path}/clang-build-analyzer/analyze-build.sh" \
          "${preset}" "${config}" "${target}" > /dev/null 2>&1; then
        log_info "ClangBuildAnalyzer report for %s: %s" "${target}" \
          "${repo_path}/.clang-build-analyzer/clang-build-analyzer_${target}.txt"
      else
        log_warning "ClangBuildAnalyzer report for %s not produced" "${target}"
      fi
    done
  elif [ "${trace}" == "true" ]; then
    log_warning "Trace enabled but ClangBuildAnalyzer not in PATH; .json traces kept in %s" "${build_dir}"
  fi

  {
    echo "Build profile: preset=${preset} config=${config} jobs=${jobs} trace=${trace} clean=${clean}"
    echo "Compiler: ${CC} / ${CXX} ($(clang++ --version | head -n 1))"
    echo "Generated: $(date --iso-8601=seconds)"
    printf 'Phase timings:\n'
    printf '  %s\n' "${PHASE_TIMINGS[@]}"
    echo "Reports: ${report_dir}"
  } | tee "${report_dir}/summary.txt"

  log_info "Profile complete. Reports: %s" "${report_dir}"
  if [ "${build_status}" -ne 0 ]; then
    log_error "Build failed (exit %s); see %s" "${build_status}" "${report_dir}"
    exit "${build_status}"
  fi
}

main "$@"
