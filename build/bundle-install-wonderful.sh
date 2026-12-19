#!/usr/bin/env bash
# Install the bundled Wonderful toolchain into /opt/wonderful.
#
# /opt/wonderful specifically, not just any writable location: upstream
# Wonderful binaries (bin/wf-env, the gcc-ia16-elf driver, and the syslibs
# Makefiles under target/wswan) hardcode /opt/wonderful as their install
# prefix, so a toolchain staged anywhere else does not work as-is.
#
# Run this from the release bundle root (the directory containing
# ./wonderful/). It copies ./wonderful/. into /opt/wonderful via sudo.
# Refuses to overwrite an existing install unless --force is given.
set -euo pipefail

if [[ $# -gt 1 || ( $# -eq 1 && "$1" != "--force" ) ]]; then
    echo "Usage: $0 [--force]" >&2
    echo "  --force  overwrite an existing /opt/wonderful install" >&2
    exit 1
fi

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
WONDERFUL_SRC="$SCRIPT_DIR/wonderful"
TARGET_ROOT="/opt/wonderful"

if [[ ! -d "$WONDERFUL_SRC" ]]; then
    echo "error: bundled toolchain not found: $WONDERFUL_SRC" >&2
    echo "Run this script from the release bundle root, next to ./wonderful/." >&2
    exit 1
fi

if [[ -e "$TARGET_ROOT/bin/wf-env" && "${1:-}" != "--force" ]]; then
    echo "error: $TARGET_ROOT/bin/wf-env already exists (Wonderful is already installed)." >&2
    echo "Re-run with --force to overwrite the existing install." >&2
    exit 1
fi

echo "Installing bundled Wonderful toolchain into $TARGET_ROOT ..."
sudo mkdir -p "$TARGET_ROOT"
sudo cp -r "$WONDERFUL_SRC"/. "$TARGET_ROOT"/

echo "Installed Wonderful to $TARGET_ROOT"
echo "Verify with: ls $TARGET_ROOT/bin/wf-env"
