#!/usr/bin/env bash
set -euo pipefail

if [[ $# -ne 1 ]]; then
    echo "Usage: $0 <target-root>" >&2
    exit 1
fi

TARGET_ROOT="$1"

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
MANIFEST="${WONDERFUL_MANIFEST:-$SCRIPT_DIR/../src/lib/compiler/wsc/wonderfulPackages.json}"
PKG_CACHE="${WONDERFUL_PKG_CACHE:-}"
BASE_URL="https://wonderful.asie.pl/packages/rolling/linux"

for tool in jq curl sha256sum tar; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        echo "error: required tool '$tool' not found in PATH" >&2
        exit 1
    fi
done

if [[ ! -f "$MANIFEST" ]]; then
    echo "error: manifest not found: $MANIFEST" >&2
    exit 1
fi

if ! jq -e '.packages and (.packages | length > 0) and all(.packages[]; .name and .version and .arch and .sha256)' "$MANIFEST" >/dev/null; then
    echo "error: manifest $MANIFEST does not contain valid packages (name, version, arch, sha256)" >&2
    exit 1
fi

mkdir -p "$TARGET_ROOT"

TMP_DIR="$(mktemp -d)"
trap 'rm -rf "$TMP_DIR"' EXIT

PACKAGE_COUNT="$(jq -r '.packages | length' "$MANIFEST")"

declare -a PKG_NAMES=()
declare -a PKG_VERSIONS=()

for ((i = 0; i < PACKAGE_COUNT; i++)); do
    name="$(jq -r ".packages[$i].name" "$MANIFEST")"
    version="$(jq -r ".packages[$i].version" "$MANIFEST")"
    arch="$(jq -r ".packages[$i].arch" "$MANIFEST")"
    expected_sha256="$(jq -r ".packages[$i].sha256" "$MANIFEST")"

    PKG_NAMES+=("$name")
    PKG_VERSIONS+=("$version")

    file="${name}-${version}-${arch}.pkg.tar.xz"
    pkg_path=""
    cache_actual=""

    if [[ -n "$PKG_CACHE" && -f "$PKG_CACHE/$file" ]]; then
        cache_actual="$(sha256sum "$PKG_CACHE/$file" | awk '{print $1}')"
        if [[ "$cache_actual" == "$expected_sha256" ]]; then
            pkg_path="$PKG_CACHE/$file"
        else
            echo "warning: cached $file failed SHA-256 verification; downloading a fresh copy" >&2
        fi
    fi

    if [[ -z "$pkg_path" ]]; then
        # The Wonderful repo is flat under the repo arch (pacman $arch), even
        # for arch=any packages; only the filename carries the package arch.
        url="${BASE_URL}/${WONDERFUL_REPO_ARCH:-x86_64}/${file}"
        dest="$TMP_DIR/$file"
        if ! curl -fL --retry 3 -o "$dest" "$url"; then
            if [[ -n "$cache_actual" ]]; then
                echo "error: SHA-256 mismatch for package $name: expected $expected_sha256, actual $cache_actual (cached copy failed verification and download from $url failed)" >&2
            else
                echo "error: failed to download package $name from $url" >&2
            fi
            exit 1
        fi
        actual_sha256="$(sha256sum "$dest" | awk '{print $1}')"
        if [[ "$actual_sha256" != "$expected_sha256" ]]; then
            echo "error: SHA-256 mismatch for package $name: expected $expected_sha256, actual $actual_sha256" >&2
            exit 1
        fi
        pkg_path="$dest"
    fi

    tar -xJf "$pkg_path" -C "$TARGET_ROOT" \
        --exclude='.PKGINFO' --exclude='./.PKGINFO' \
        --exclude='.MTREE' --exclude='./.MTREE' \
        --exclude='.BUILDINFO' --exclude='./.BUILDINFO' \
        --exclude='.INSTALL' --exclude='./.INSTALL' \
        --exclude='.CHANGELOG' --exclude='./.CHANGELOG'
done

for ((i = 0; i < PACKAGE_COUNT; i++)); do
    name="${PKG_NAMES[$i]}"
    version="${PKG_VERSIONS[$i]}"
    desc_dir="$TARGET_ROOT/pacman/db/local/${name}-${version}"
    mkdir -p "$desc_dir"
    printf '%%NAME%%\n%s\n\n%%VERSION%%\n%s\n\n' "$name" "$version" > "$desc_dir/desc"
done

echo "Installed $PACKAGE_COUNT Wonderful package(s) into $TARGET_ROOT"
