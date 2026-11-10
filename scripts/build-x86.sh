#!/usr/bin/env bash
set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CACHE_DIR="${XDG_CACHE_HOME:-${HOME}/.cache}/vcpkg-main-menu-video-player-x86"
DOWNLOADS_DIR="${XDG_CACHE_HOME:-${HOME}/.cache}/mmvp-vcpkg-downloads-x86"
mkdir -p "${CACHE_DIR}" "${DOWNLOADS_DIR}"

CONTAINER_ENGINE="${MMVP_CONTAINER_ENGINE:-podman}"
BUILDER_IMAGE="${MMVP_BUILDER_IMAGE_X86:-localhost/main-menu-video-player-builder-x86:latest}"
if ! "${CONTAINER_ENGINE}" image inspect "${BUILDER_IMAGE}" >/dev/null 2>&1; then
    "${CONTAINER_ENGINE}" build --tag "${BUILDER_IMAGE}" \
        --file "${PROJECT_DIR}/Containerfile.x86" "${PROJECT_DIR}"
fi

"${CONTAINER_ENGINE}" run --rm \
    --entrypoint /work/scripts/container-build-x86.sh \
    -v "${PROJECT_DIR}:/work:Z" \
    -v "${CACHE_DIR}:/vcpkg-cache:Z" \
    -v "${DOWNLOADS_DIR}:/opt/vcpkg/downloads:Z" \
    "${BUILDER_IMAGE}"
