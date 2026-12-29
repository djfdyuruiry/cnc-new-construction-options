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

  local source_dir="${build_path}/msvc-wine-td/RelWithDebInfo/td"

  if [ ! -f "${source_dir}/nco-td.exe" ]; then
    error_and_exit "MSVC build did not produce ${source_dir}/nco-td.exe"
  fi

  log_info "Deploying MSVC Game Binary and DLLs to ${TD_DATA_PATH}"
  cp -fv "${source_dir}/nco-td.exe" "${TD_DATA_PATH}/nco-td.exe"
  cp -fv "${source_dir}"/*.dll "${TD_DATA_PATH}/"
}

main "$@"
