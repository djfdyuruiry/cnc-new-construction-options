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

  local source_dir="${build_path}/msvc-wine-ra/RelWithDebInfo/ra"

  if [ ! -f "${source_dir}/nco-ra.exe" ]; then
    error_and_exit "MSVC build did not produce ${source_dir}/nco-ra.exe"
  fi

  log_info "Deploying MSVC Game Binary and DLLs to ${RA_DATA_PATH}"
  cp -fv "${source_dir}/nco-ra.exe" "${RA_DATA_PATH}/nco-ra.exe"
  cp -fv "${source_dir}"/*.dll "${RA_DATA_PATH}/"
}

main "$@"
