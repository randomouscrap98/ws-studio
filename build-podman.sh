#!/usr/bin/env bash
# Build a GB Studio Linux release using podman.
#
# The host needs ONLY podman (and git to have this checkout) plus network
# access. No node, npm, yarn, or Wonderful toolchain is required — or
# even looked for — on the host: the image build downloads Arch packages,
# Node.js, and the pinned Wonderful packages, and the release build
# itself (npm install, Electron download, forging) runs in the container.
#
# Usage: ./build-podman.sh
#
# Optional: WONDERFUL_PKG_CACHE=/path/to/dir ./build-podman.sh
#   Reuses already-downloaded Wonderful .pkg.tar.xz files from that
#   directory during the image build (still SHA-256-verified by
#   build/install-wonderful.sh against wonderfulPackages.json).
#
# Results land in ./dist/ (dist/gb-studio-<version>-linux-x64.tar.gz and
# the extracted dist/gb-studio-<version>-linux-x64/ directory).
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "${SCRIPT_DIR}"

if ! command -v podman >/dev/null 2>&1; then
  echo "error: podman not found on PATH." >&2
  echo "Install it on the host (Arch: sudo pacman -S podman) and re-run." >&2
  echo "Nothing else (node/npm/yarn) is needed on the host." >&2
  exit 1
fi

# Fail fast with a clear message instead of a cryptic mid-build error.
for required in build-release.sh build/install-wonderful.sh src/lib/compiler/wsc/wonderfulPackages.json; do
  if [[ ! -f "${required}" ]]; then
    echo "error: required file missing: ${SCRIPT_DIR}/${required}" >&2
    exit 1
  fi
done

build_args=()
if [[ -n "${WONDERFUL_PKG_CACHE:-}" ]]; then
  if [[ ! -d "${WONDERFUL_PKG_CACHE}" ]]; then
    echo "error: WONDERFUL_PKG_CACHE is not a directory: ${WONDERFUL_PKG_CACHE}" >&2
    exit 1
  fi
  cache_abs="$(cd "${WONDERFUL_PKG_CACHE}" && pwd)"
  build_args+=(--volume "${cache_abs}:/wonderful-pkg-cache:ro"
               --build-arg WONDERFUL_PKG_CACHE=/wonderful-pkg-cache)
fi

echo "==> Building builder image (gb-studio-builder)..."
# Containerfile is in the context root; .containerignore keeps the
# context small (the source tree itself is bind-mounted below).
podman build -t gb-studio-builder -f Containerfile "${build_args[@]}" .

echo "==> Running build-release.sh in container..."
# - Source checkout bind-mounted rw at /work (rootless podman maps
#   container root to the host user, so dist/ stays owned by you).
#   No :label/:security-opt juggling: SELinux is off on Arch, so the
#   plain mount works as-is. Add :rw explicitly for clarity.
# - Named volumes persist the npm cache and the Electron download cache
#   between runs, so repeat builds don't re-download either one.
# - GIT_DISCOVERY_ACROSS_FILESYSTEM=1: webpack's git-revision plugin runs
#   git inside /work, and a bind mount is a separate filesystem — git
#   stops discovery at the boundary ("Stopping at filesystem boundary")
#   unless told otherwise.
podman run --rm \
  -e GIT_DISCOVERY_ACROSS_FILESYSTEM=1 \
  -v "${SCRIPT_DIR}:/work:rw" \
  -v gb-studio-npm-cache:/root/.npm \
  -v gb-studio-elec-cache:/root/.cache/electron \
  -w /work \
  gb-studio-builder \
  ./build-release.sh

echo "==> Done. Release bundle:"
ls -lh dist/
echo "Full path: ${SCRIPT_DIR}/dist/"
