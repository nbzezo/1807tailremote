#!/usr/bin/env bash
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
build_dir="${TAILREMOTE_BUILD_DIR:-$root/.build/ubuntu-gnome}"
export TAILRTC_MBEDTLS_PREFIX="${TAILRTC_MBEDTLS_PREFIX:-$root/.build/ubuntu-mbedtls}"
for command in cmake ninja pkg-config cc dpkg-shlibdeps; do
    command -v "$command" >/dev/null || { echo "Missing build dependency: $command" >&2; exit 1; }
done
pkg-config --exists wayland-client wayland-protocols gio-unix-2.0 libpipewire-0.3
bash "$root/tailrtc/scripts/build_mbedtls_min.sh"
cmake -S "$root/linux" -B "$build_dir" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release -DTAILREMOTE_USE_PORTAL=ON \
    -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_INSTALL_LIBDIR=lib \
    -DMBEDTLS_INCLUDE_DIR="$TAILRTC_MBEDTLS_PREFIX/include" "$@"
cmake --build "$build_dir" --parallel
ctest --test-dir "$build_dir" --output-on-failure
(cd "$build_dir" && cpack -G DEB)
