#!/usr/bin/env bash
# Build the msvc-wine toolchain image, then the NCO build image on top
# of it, and run a preset (a CMake preset name such as msvc-wine-release
# or msvc-wine-td, or smoke/shell; default: msvc-wine-td) with the
# repo bind-mounted at /build. Artifacts land in the repo's own
# build/<presetName>/, so no docker cp is needed.
#
# Layer order is deliberate: the toolchain image (MSVC download) is
# built first and cached independently, so iterating on the build
# image / entrypoint never re-downloads MSVC.
# Set SKIP_TOOLCHAIN_BUILD=1 / SKIP_BUILD_IMAGE=1 to skip rebuilds.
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

	if [ -z "${SKIP_TOOLCHAIN_BUILD:-}" ]; then
		echo "Building toolchain image (MSVC download, cached after first run)..."
		docker build --file "${script_path}/Dockerfile" \
			--progress=plain \
			-t "nco-msvc-wine:latest" "${repo_path}"
	fi

	if [ -z "${SKIP_BUILD_IMAGE:-}" ]; then
		echo "Building NCO build image..."
		docker build --file "${script_path}/build.Dockerfile" \
			--build-arg "UID=$(id -u)" \
			--build-arg "GID=$(id -g)" \
			--progress=plain \
			-t "nco-msvc-wine-build:latest" "${repo_path}"
	fi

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
