#!/usr/bin/env bash
# Build the msvc-wine Docker image (multi-stage: toolchain + build),
# then run a preset (a CMake preset name such as msvc-wine-release
# or msvc-wine-td, or smoke/shell; default: msvc-wine-td) with the
# repo bind-mounted at /build. Artifacts land in the repo's own
# build/<presetName>/, so no docker cp is needed.
#
# Docker layer caching handles rebuilds: re-running this script only
# rebuilds the layers that changed (the toolchain download is cached
# with a BuildKit cache mount).
set -eEuo pipefail

script_path="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
repo_path="$(cd "${script_path}/../../.." && pwd)"

export DOCKER_BUILDKIT=1

function main() {
	local preset="${1:-msvc-wine-td}"

	if [[ "${preset}" != "msvc-wine-release" && "${preset}" != "msvc-wine-td" && "${preset}" != "msvc-wine-ra" && "${preset}" != "msvc-wine-remaster" && "${preset}" != "msvc-wine-td-remaster" && "${preset}" != "msvc-wine-ra-remaster" && "${preset}" != "smoke" && "${preset}" != "shell" ]]; then
		echo "ERROR: preset must be msvc-wine-release|msvc-wine-td|msvc-wine-ra|msvc-wine-remaster|msvc-wine-td-remaster|msvc-wine-ra-remaster|smoke|shell" >&2
		exit 1
	fi

	docker build --file "${script_path}/Dockerfile" --target build \
		--build-arg "UID=$(id -u)" \
		--build-arg "GID=$(id -g)" \
		--progress=plain \
		-t "nco-msvc-wine-build:latest" "${repo_path}"

	local run_flags=()
	if [ "${preset}" = "shell" ]; then
		run_flags+=(-it)
	fi

	docker rm -f nco-msvc-wine-build &>/dev/null || :
	docker run --name nco-msvc-wine-build "${run_flags[@]}" --rm \
		-v "${repo_path}:/build" \
		-e CMAKE_MAKE_PROGRAM=ninja \
		"nco-msvc-wine-build:latest" "${preset}"
}

main "$@"
