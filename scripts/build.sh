#!/usr/bin/env bash
# Builds Merge into build/libmerge.so. Run through `qpm2 build` (restores
# dependencies and exports the resolved NDK) or directly with
# ANDROID_NDK_HOME set.
set -euo pipefail
cd "$(dirname "$0")/.."

if [[ "${1:-}" == "--clean" ]]; then
    rm -rf build
fi

mkdir -p build

if [[ -z "${ANDROID_NDK_HOME:-}" && -f ndkpath.txt ]]; then
    export ANDROID_NDK_HOME="$(cat ndkpath.txt)"
fi

BUILD_TYPE="${BUILD_TYPE:-RelWithDebInfo}"

if [[ ! -f toolchain.json ]]; then
    echo "toolchain.json missing: run 'qpm2 restore' first" >&2
    exit 1
fi

cmake -G "Ninja" -DCMAKE_BUILD_TYPE="${BUILD_TYPE}" -B build
cmake --build build
