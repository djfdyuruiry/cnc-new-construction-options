#! /usr/bin/env bash
# shellcheck source-path=SCRIPTDIR
set -eEuo pipefail

script_path="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

. "${script_path}/lib/vars.sh"
. "${script_path}/lib/functions.sh"

function main() {
  local preset="${1:-}"
  local build_type="${2:-}"

  resolve_data_path "TD_DATA_PATH" "${default_td_data_path}"

  if [[ "${preset}" =~ ^nco.* ]]; then
    # custom cmake preset passed, remove it before forwarding args to game
    shift
  fi

  if [ -z "${preset}" ]; then
    preset="tiberian-dawn-debug"
  fi

  if [[ "${build_type}" =~ ^(Debug|RelWithDebInfo)$ ]]; then
    # custom build preset passed, remove it before forwarding args to game
    shift
  elif [[ "${preset}" =~ ^.+-debug$ ]]; then
    build_type="Debug"
  else
    build_type="RelWithDebInfo"
  fi

  "${script_path}/1.build.sh" "${preset}" "${build_type}" "$@"
  "${script_path}/2.deploy.sh" "${preset}" "td" "nco-td" "${TD_DATA_PATH}/nco-td-dev"

  log_info "Deployed to ${TD_DATA_PATH}/nco-td-dev"
}

main "$@"
