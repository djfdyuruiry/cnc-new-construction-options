#! /usr/bin/env bash
# shellcheck source-path=SCRIPTDIR
set -eEuo pipefail

script_path="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

. "${script_path}/../../lib/vars.sh"
. "${script_path}/../../lib/functions.sh"

function main() {
  "${script_path}/7a.build-td.sh"
  "${script_path}/../../88.deploy-and-run-remaster.sh"
}

main "$@"
