#! /usr/bin/env bash
# shellcheck source-path=SCRIPTDIR
set -eEuo pipefail

script_path="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

. "${script_path}/../lib/vars.sh"
. "${script_path}/../lib/functions.sh"

function main() {
  log_info "Building MSVC (Wine) standalone release (TD + RA) via Docker"

  "${script_path}/../docker/msvc-wine/build.sh" msvc-wine-release
}

main "$@"
