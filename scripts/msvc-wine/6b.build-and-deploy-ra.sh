#! /usr/bin/env bash
# shellcheck source-path=SCRIPTDIR
set -eEuo pipefail

script_path="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

. "${script_path}/../lib/vars.sh"
. "${script_path}/../lib/functions.sh"

function main() {
  "${script_path}/4b.build-ra.sh"
  "${script_path}/5b.deploy-ra.sh"
}

main "$@"
