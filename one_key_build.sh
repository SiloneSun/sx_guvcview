#!/usr/bin/env bash

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BUILD_DIR="${SCRIPT_DIR}/build_sx"
INSTALL_DIR="${SCRIPT_DIR}/install_sx"
BUILD_TYPE="${BUILD_TYPE:-RelWithDebInfo}"
JOBS="${JOBS:-$(nproc)}"

usage() {
    cat <<EOF
Usage:
  ./one_key_build.sh [build|install|clean|rebuild]

Commands:
  build    Configure and build guvcview. This is the default command.
  install  Configure, build, and install into ./install_sx.
  clean    Remove ./build_sx and ./install_sx.
  rebuild  Clean first, then configure and build.

Environment:
  BUILD_TYPE  CMake build type. Default: RelWithDebInfo
  JOBS        Parallel build jobs. Default: nproc
EOF
}

configure() {
    cmake -S "${SCRIPT_DIR}" -B "${BUILD_DIR}" \
        -DCMAKE_BUILD_TYPE="${BUILD_TYPE}" \
        -DCMAKE_INSTALL_PREFIX="${INSTALL_DIR}" \
        -DUSE_GTK3=ON \
        -DUSE_QT6=OFF \
        -DUSE_SDL2=ON \
        -DUSE_SFML=OFF \
        -DINSTALL_DEVKIT=OFF
}

build() {
    configure
    cmake --build "${BUILD_DIR}" --parallel "${JOBS}"
}

install_local() {
    build
    cmake --build "${BUILD_DIR}" --target install
}

clean() {
    rm -rf "${BUILD_DIR}" "${INSTALL_DIR}"
}

main() {
    local command="${1:-build}"

    case "${command}" in
        build)
            build
            ;;
        install)
            install_local
            ;;
        clean)
            clean
            ;;
        rebuild)
            clean
            build
            ;;
        -h|--help|help)
            usage
            ;;
        *)
            echo "Unknown command: ${command}" >&2
            usage >&2
            exit 1
            ;;
    esac
}

main "$@"
