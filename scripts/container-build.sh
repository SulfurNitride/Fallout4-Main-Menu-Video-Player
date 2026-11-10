#!/usr/bin/env bash
set -euo pipefail

cmake \
    -S /work \
    -B /work/build/windows \
    -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_TOOLCHAIN_FILE="${VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake" \
    -DVCPKG_CHAINLOAD_TOOLCHAIN_FILE=/work/cmake/windows-msvc-clang.cmake \
    -DVCPKG_APPLOCAL_DEPS=OFF \
    -DVCPKG_OVERLAY_PORTS=/work/cmake/ports \
    -DVCPKG_OVERLAY_TRIPLETS=/work/cmake/triplets \
    -DVCPKG_TARGET_TRIPLET=x64-windows-clang-linux \
    -DVCPKG_HOST_TRIPLET=x64-linux

cmake --build /work/build/windows \
    --target mmvp_decode_smoke mmvp_audio_smoke mmvp_layout_smoke \
             mmvp_scaler_smoke mmvp_sws_benchmark mmvp_menu_smoke mmvp_media_smoke \
             mmvp_skyrim_runtime_smoke mmvp_skyrim_renderer_smoke --parallel

cmake --build /work/build/windows --target package_mod package_skyrim --parallel

mkdir -p /work/dist
package_archive="$(
    find /work/build/windows \
        -maxdepth 1 \
        -type f \
        -name 'MainMenuVideoPlayer-*-FOMOD.zip' \
        -printf '%T@ %p\n' |
        sort -nr |
        head -n 1 |
        cut -d' ' -f2-
)"

if [[ -z "${package_archive}" ]]; then
    echo "The FOMOD archive was not produced." >&2
    exit 1
fi

cmake -E copy_if_different "${package_archive}" /work/dist/

shopt -s nullglob
skyrim_archives=(/work/build/windows/MainMenuVideoPlayer-Skyrim-*.zip)
if [[ ${#skyrim_archives[@]} -eq 0 ]]; then
    echo "The Skyrim archive was not produced." >&2
    exit 1
fi
for skyrim_archive in "${skyrim_archives[@]}"; do
    cmake -E copy_if_different "${skyrim_archive}" /work/dist/
done
