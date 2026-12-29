#! /usr/bin/env bash
# shellcheck source-path=SCRIPTDIR
set -eEuo pipefail

script_path="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

. "${script_path}/../lib/vars.sh"
. "${script_path}/../lib/functions.sh"

function main() {
  if [ -z "${RA_DATA_PATH:-}" ]; then
    load_env_file_if_present
  fi

  assert_variable_exists "RA_DATA_PATH" \
    "Set the env var RA_DATA_PATH to a directory that contains Red Alert game data and try again"

  "${script_path}/6b.build-and-deploy-ra.sh"

  pushd_silent "${RA_DATA_PATH}"

  local exit_code=0
  local prefix_command=""

  if [ "${PROFILE:-false}" == "true" ]; then
    if [ -z "$(command perf)" ]; then
      error_and_exit "perf command is required to run this script"
    fi

    prefix_command="perf record"
  fi

  # Invoke the exe directly: binfmt_misc (DOSWin) routes it to Wine.
  NCO_LOG_LEVEL="debug" ${prefix_command} ./nco-ra.exe "$@" || {
    exit_code="$?"
    log_error "Game finished with non-zero exit code: ${exit_code}"
  }

  log_warning "View full game log in the default Wine prefix (AppData/Roaming/nco/nco-ra.exe.log)"

  popd_silent

  exit "${exit_code}"
}

main "$@"
