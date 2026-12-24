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

# Prefer an explicitly selected Hamlib metadata directory. Otherwise, if the
# default pkg-config resolution finds Hamlib 5, look for an installed distro
# Hamlib 4 under /usr/lib (excluding /usr/local, which often holds Hamlib 5).
if [[ -z "${JS8MODEM_HAMLIB_PKGCONFIG_DIR:-}" ]] && command -v pkg-config >/dev/null 2>&1; then
  selected_version="$(pkg-config --modversion hamlib 2>/dev/null || true)"
  if [[ ! "$selected_version" =~ ^4\. ]]; then
    for candidate in /usr/lib/pkgconfig /usr/lib/*/pkgconfig; do
      [[ -f "$candidate/hamlib.pc" ]] || continue
      candidate_version="$(PKG_CONFIG_PATH="$candidate" PKG_CONFIG_LIBDIR="$candidate" pkg-config --modversion hamlib 2>/dev/null || true)"
      if [[ "$candidate_version" =~ ^4\. ]]; then
        JS8MODEM_HAMLIB_PKGCONFIG_DIR="$candidate"
        if [[ -z "${BUILD_DIR:-}" ]]; then
          build_dir="$repo_root/build-package-hamlib4"
        fi
        echo "Using Hamlib $candidate_version from $candidate"
        break
      fi
    done
  fi
fi

for tool in cmake cpack pkg-config; do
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
