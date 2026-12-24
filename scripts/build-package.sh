#!/usr/bin/env bash
set -euo pipefail

repo_root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
build_dir="${BUILD_DIR:-$repo_root/build-package}"
output_dir="${OUTPUT_DIR:-$repo_root/dist}"
build_type="${BUILD_TYPE:-Release}"
build_jobs="${BUILD_JOBS:-2}"

if [[ -z "${PACKAGE_VERSION:-}" ]]; then
  echo "Set PACKAGE_VERSION to the Debian package version, for example:" >&2
  echo "  PACKAGE_VERSION=0.1.0 ./scripts/build-package.sh" >&2
  exit 2
fi

if [[ ! "${PACKAGE_VERSION}" =~ ^[0-9][A-Za-z0-9.+~-]*$ ]]; then
  echo "Invalid PACKAGE_VERSION: ${PACKAGE_VERSION}" >&2
  exit 2
fi

for tool in cmake cpack; do
  if ! command -v "$tool" >/dev/null 2>&1; then
    echo "Required tool not found: $tool" >&2
    exit 2
  fi
done

if [[ ! -f "$repo_root/third_party/JS8Core/CMakeLists.txt" && -z "${JS8MODEM_CORE_DIR:-}" ]]; then
  echo "JS8Core submodule is missing. Run:" >&2
  echo "  git submodule update --init --recursive" >&2
  echo "or set JS8MODEM_CORE_DIR to the pinned JS8Core source." >&2
  exit 2
fi

cmake_args=(
  -S "$repo_root"
  -B "$build_dir"
  -DCMAKE_BUILD_TYPE="$build_type"
  -DJS8MODEM_PACKAGE_VERSION="$PACKAGE_VERSION"
)

if [[ -n "${JS8MODEM_CORE_DIR:-}" ]]; then
  cmake_args+=("-DJS8MODEM_CORE_DIR=$JS8MODEM_CORE_DIR")
fi
if [[ -n "${JS8MODEM_HAMLIB_PKGCONFIG_DIR:-}" ]]; then
  cmake_args+=("-DJS8MODEM_HAMLIB_PKGCONFIG_DIR=$JS8MODEM_HAMLIB_PKGCONFIG_DIR")
fi

cmake "${cmake_args[@]}"
cmake --build "$build_dir" --parallel "$build_jobs"

mkdir -p "$output_dir"
cpack --config "$build_dir/CPackConfig.cmake" -G DEB -B "$output_dir"

printf 'Debian package built: '
find "$output_dir" -maxdepth 1 -type f -name "js8modem_${PACKAGE_VERSION}_*.deb" -print
