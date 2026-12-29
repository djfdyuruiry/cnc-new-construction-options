#! /usr/bin/env bash
# shellcheck source-path=SCRIPTDIR
set -eEuo pipefail

script_path="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

. "${script_path}/../../lib/vars.sh"
. "${script_path}/../../lib/functions.sh"

function main() {
  log_info "Building MSVC (Wine) remaster release (TD + RA) via Docker"

  "${script_path}/../../docker/msvc-wine/build.sh" msvc-wine-remaster

  local source_dir="${build_path}/msvc-wine-remaster/NCO_TD"
  local target_dir="${build_path}/windows-output/NCO_TD"

  if [ ! -f "${source_dir}/Data/TiberianDawn.dll" ]; then
    error_and_exit "MSVC remaster build did not produce ${source_dir}/Data/TiberianDawn.dll"
  fi

  log_info "Staging remaster mod for 88.deploy-and-run-remaster.sh: ${target_dir}"
  rm -rf "${target_dir}"
  mkdir -p "${build_path}/windows-output"
  cp -rf "${source_dir}" "${build_path}/windows-output/"

  source_dir="${build_path}/msvc-wine-remaster/NCO_RA"
  target_dir="${build_path}/windows-output/NCO_RA"

  if [ ! -f "${source_dir}/Data/RedAlert.dll" ]; then
    error_and_exit "MSVC remaster build did not produce ${source_dir}/Data/RedAlert.dll"
  fi

  log_info "Staging remaster mod for 88.deploy-and-run-remaster.sh: ${target_dir}"
  rm -rf "${target_dir}"
  mkdir -p "${build_path}/windows-output"
  cp -rf "${source_dir}" "${build_path}/windows-output/"

  if [ ! -f "${build_path}/windows-output/NCO_TD/Data/TiberianDawn.dll" ] || [ ! -f "${build_path}/windows-output/NCO_RA/Data/RedAlert.dll" ]; then
    error_and_exit "Staged remaster mods are missing DLLs under ${build_path}/windows-output"
  fi
}

main "$@"
