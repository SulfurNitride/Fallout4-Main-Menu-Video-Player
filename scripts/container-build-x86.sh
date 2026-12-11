#!/usr/bin/env bash
set -euo pipefail

cmake \
    -S /work \
    -B /work/build/x86-windows \
    -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_TOOLCHAIN_FILE="${VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake" \
    -DVCPKG_CHAINLOAD_TOOLCHAIN_FILE=/work/cmake/windows-msvc-clang-x86.cmake \
    -DVCPKG_APPLOCAL_DEPS=OFF \
    -DVCPKG_OVERLAY_PORTS=/work/cmake/ports \
    -DVCPKG_OVERLAY_TRIPLETS=/work/cmake/triplets \
    -DVCPKG_TARGET_TRIPLET=x86-windows-clang-linux \
    -DVCPKG_HOST_TRIPLET=x64-linux

# The shared core and its smoke tests; the game adapters are added per game.
cmake --build /work/build/x86-windows \
    --target mmvp_core mmvp_menu_smoke mmvp_decode_smoke mmvp_decode_benchmark mmvp_layout_smoke \
             mmvp_scaler_smoke mmvp_audio_smoke MainMenuVideoPlayerOblivion package_oblivion --parallel
