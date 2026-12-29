#! /usr/bin/env bash
# shellcheck source-path=SCRIPTDIR
set -eEuo pipefail

script_path="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

. "${script_path}/../lib/vars.sh"
. "${script_path}/../lib/functions.sh"

function main() {
  if [ -z "${TD_DATA_PATH:-}" ]; then
    load_env_file_if_present
  fi

  assert_variable_exists "TD_DATA_PATH" \
    "Set the env var TD_DATA_PATH to a directory that contains Tiberian Dawn game data and try again"

  "${script_path}/4a.build-td.sh"
  "${script_path}/5a.deploy-td.sh"

  pushd_silent "${TD_DATA_PATH}"

  local exit_code=0

  env -u WAYLAND_DISPLAY DISPLAY="${DISPLAY:-:0}" WINEDEBUG=-all \
    wine ./nco-td.exe -CHEAT "$@" || {
    exit_code="$?"
    log_error "Game finished with non-zero exit code: ${exit_code}"
  }

  log_warning "View full game log in the default Wine prefix (AppData/Roaming/nco/nco-td.exe.log)"

  popd_silent

  exit "${exit_code}"
}

main "$@"
