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

  "${script_path}/4b.build-ra.sh"
  "${script_path}/5b.deploy-ra.sh"

  pushd_silent "${RA_DATA_PATH}"

  local exit_code=0

  env -u WAYLAND_DISPLAY DISPLAY="${DISPLAY:-:0}" WINEDEBUG=-all \
    wine ./nco-ra.exe "$@" || {
    exit_code="$?"
    log_error "Game finished with non-zero exit code: ${exit_code}"
  }

  log_warning "View full game log in the default Wine prefix (AppData/Roaming/nco/nco-ra.exe.log)"

  popd_silent

  exit "${exit_code}"
}

main "$@"
