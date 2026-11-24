#!/usr/bin/env bash
## Build a WonderSwan Color product ROM through the GB Studio CLI.
#
# Usage: wsc/tools/build_product.sh PROJECT.gbsproj OUT.wsc [STATE_DIR]
#
# STATE_DIR holds the ejected export, generated converter output and build
# tree. It defaults to the CLI's per-project directory under wsc/build/.
# Set WONDERFUL_TOOLCHAIN to the Wonderful install (default /opt/wonderful).
set -euo pipefail

if [[ $# -lt 2 || $# -gt 3 ]]; then
    echo "usage: $0 PROJECT.gbsproj OUT.wsc [STATE_DIR]" >&2
    exit 2
fi

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
repo="$(cd "$here/../.." && pwd)"
project="$(cd "$(dirname "$1")" && pwd)/$(basename "$1")"
destination="$2"
state="${3:-${WSC_PRODUCT_STATE:-}}"
cli="$repo/out/cli/gb-studio-cli.js"

if [[ ! -f "$project" ]]; then
    echo "error: project file not found: $project" >&2
    exit 1
fi
if [[ -n "$state" ]]; then
    state="$(mkdir -p "$state" && cd "$state" && pwd)"
fi

# shellcheck source=ensure-cli.sh
source "$here/ensure-cli.sh"
ensure_cli "$repo" "$cli"

# A build with its own state directory also owns its CLI temp tree. Product
# tests use different projects and run at the same time, so a shared
# _gbsbuild directory would let them overwrite each other's export.
if [[ -n "$state" ]]; then
    tmp="$state/cli-tmp"
else
    tmp="$repo/wsc/build/cli-tmp"
fi
mkdir -p "$tmp" "$(dirname "$destination")"

# WSC_FPS lets the test harness pin old product tests to GB timing (60).
# "default" means pass no --fps so the CLI uses its WonderSwan default (75.47).
fps_args=()
if [[ -n "${WSC_FPS:-}" && "$WSC_FPS" != "default" ]]; then
    fps_args=(--fps "$WSC_FPS")
fi

# ELECTRON_OVERRIDE_DIST_PATH stops electron/index.js downloading the Electron
# binary when the CLI imports `app`; no Electron process is ever started.
if [[ -n "$state" ]]; then
    WSC_PRODUCT_STATE="$state" \
    TMPDIR="$tmp" \
    ELECTRON_OVERRIDE_DIST_PATH="$repo/node_modules/electron/dist" \
    ELECTRON_SKIP_BINARY_DOWNLOAD=1 \
        node "$cli" make:wsc "$project" "$destination" "${fps_args[@]}"
else
    TMPDIR="$tmp" \
    ELECTRON_OVERRIDE_DIST_PATH="$repo/node_modules/electron/dist" \
    ELECTRON_SKIP_BINARY_DOWNLOAD=1 \
        node "$cli" make:wsc "$project" "$destination" "${fps_args[@]}"
fi
