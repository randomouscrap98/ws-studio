#!/usr/bin/env bash
# Direct (non-Podman) release build for ws-studio on Linux x64, no yarn.
# Works inside the Podman image (Containerfile CMD runs it with cwd=/work,
# /opt/wonderful present, node from the image) and directly on a host.
#
# Env overrides:
#   WONDERFUL_TOOLCHAIN   Wonderful root to build against (default /opt/wonderful)
#   SKIP_WONDERFUL_BUNDLE=1  skip bundling a Wonderful toolchain into the release
#   WONDERFUL_PKG_CACHE   inherited by build/install-wonderful.sh
set -euo pipefail

cd -- "$(dirname -- "${BASH_SOURCE[0]}")"

# --- Version ---------------------------------------------------------------
if command -v jq >/dev/null 2>&1; then
    VERSION="$(jq -r '.version' package.json)"
else
    VERSION="$(node -p "require('./package.json').version")"
fi

DIST="dist/gb-studio-$VERSION-linux-x64"
PACKAGED_DIR="out/GB Studio-linux-x64"

# --- Required commands -----------------------------------------------------
missing=()
for cmd in node npm npx jq curl tar sha256sum; do
    if ! command -v "$cmd" >/dev/null 2>&1; then
        missing+=("$cmd")
    fi
done
if [[ ${#missing[@]} -ne 0 ]]; then
    echo "error: missing required command(s): ${missing[*]}" >&2
    echo "Install them (Arch: sudo pacman -S nodejs npm jq curl tar coreutils) and re-run." >&2
    exit 1
fi

# --- Dependencies ----------------------------------------------------------
# Needed for bare Podman/host runs where node_modules was never installed.
# Prefer yarn (the Podman image path): npm's own resolution differs from
# yarn.lock (wrong ajv breaks forge packaging).
if [[ ! -x node_modules/.bin/electron-forge ]]; then
    if command -v yarn >/dev/null 2>&1 && [[ -f yarn.lock ]]; then
        echo "node_modules/.bin/electron-forge not found; installing with Yarn Berry..."
        # Mutable install (no --immutable): the committed lockfile lags
        # package.json ranges (verified: a mutable install rewrites ~3k
        # lockfile lines), so immutable can never pass on this tree.
        # Back up yarn.lock and restore it afterwards to keep the checkout
        # clean (bind mount = host tree in the podman track); node_modules
        # persists, so reruns are cheap.
        # Age gate off: pinned versions only; the gate would rot installs.
        # Approved git repos: Berry converts the https @electron/node-gyp
        # git dep to ssh transport, but the project rc approves only the
        # https form — the env var adds the ssh form for this install.
        LOCK_BAK="$(mktemp)"
        cp yarn.lock "$LOCK_BAK"
        rc=0
        YARN_NPM_MINIMAL_AGE_GATE=0 YARN_APPROVED_GIT_REPOSITORIES=ssh://git@github.com/electron/node-gyp.git yarn install || rc=$?
        cp "$LOCK_BAK" yarn.lock
        rm -f "$LOCK_BAK"
        [[ $rc -eq 0 ]] || exit $rc
    else
        echo "node_modules/.bin/electron-forge not found; yarn unavailable, falling back to npm..."
        # --legacy-peer-deps: yarn.lock-era tree; npm strict peer resolution
        # rejects e.g. @electron/fuses ^2 (root) vs ^1 peer (plugin-fuses),
        # which yarn tolerates. Best effort only: npm resolution may still
        # differ from yarn.lock and break forge packaging — yarn preferred.
        npm install --no-audit --no-fund --legacy-peer-deps
    fi
fi

# --- Wonderful toolchain ---------------------------------------------------
TOOLCHAIN_ROOT="${WONDERFUL_TOOLCHAIN:-/opt/wonderful}"
toolchain_missing=()
for rel in \
    "target/wswan/medium/makedefs.mk" \
    "bin/wf-wswantool" \
    "toolchain/gcc-ia16-elf/bin/ia16-elf-gcc"; do
    if [[ ! -e "$TOOLCHAIN_ROOT/$rel" ]]; then
        toolchain_missing+=("$TOOLCHAIN_ROOT/$rel")
    fi
done
if [[ ${#toolchain_missing[@]} -ne 0 ]]; then
    echo "error: Wonderful toolchain at $TOOLCHAIN_ROOT is incomplete; missing:" >&2
    for f in "${toolchain_missing[@]}"; do
        echo "  $f" >&2
    done
    echo "Install it first (this script does not sudo):" >&2
    echo "  sudo build/install-wonderful.sh /opt/wonderful" >&2
    echo "or point WONDERFUL_TOOLCHAIN at an existing install." >&2
    exit 1
fi

# --- Stage WSC resources ---------------------------------------------------
# forge.config.js puts build-resources/wsc into extraResource, landing at
# resources/wsc/... in the packaged app where resolveWscRoot finds it via
# process.resourcesPath. Everything must stay loose files: at build time
# buildWsc copies this tree (plus the appData/engine/gbvm subset staged
# below) into the state dir and runs make there — make/gcc cannot read
# engine sources from inside the asar archive, and the packaged path
# contains a space.
echo "Staging build-resources (wsc, src, appData) ..."
rm -rf build-resources
mkdir -p build-resources/wsc/doctor
for entry in product engine.mk include src tools host toolchain; do
    cp -r "wsc/$entry" "build-resources/wsc/$entry"
done
cp -r wsc/doctor/project build-resources/wsc/doctor/project
rm -rf build-resources/wsc/doctor/project/build
find build-resources/wsc -name __pycache__ -type d -prune -exec rm -rf {} +
# buildWsc also copies $(ROOT_DIR)/src/lib/compiler/wsc into its build tree
# (make walks d2c.ts/s2c.ts as stamp prerequisites even when prebuilt).
mkdir -p build-resources/src/lib/compiler
cp -r src/lib/compiler/wsc build-resources/src/lib/compiler/wsc
# appData/engine/gbvm subset, loose for the same reason (mirrors the
# after-copy hook's disallowedDirs exclusions).
mkdir -p build-resources/appData/engine
cp -r appData/engine/gbvm build-resources/appData/engine/gbvm
rm -rf build-resources/appData/engine/gbvm/test build-resources/appData/engine/gbvm/examples

# --- CLI -------------------------------------------------------------------
echo "Building CLI (out/cli/gb-studio-cli.js) ..."
NO_TYPE_CHECKING=1 npm run make:cli
if [[ ! -f out/cli/gb-studio-cli.js ]]; then
    echo "error: out/cli/gb-studio-cli.js missing after npm run make:cli" >&2
    exit 1
fi

# --- Package ---------------------------------------------------------------
# npm as the Electron Packager package manager (GBS_PACKAGER_PM in
# forge.config.js). If electron-forge fails here, stop and report its exact
# error verbatim -- do not shim yarn silently.
echo "Packaging with electron-forge (packageManager=npm) ..."
rm -rf "$PACKAGED_DIR"
GBS_PACKAGER_PM=npm NODE_ENV=production npx electron-forge package --arch=x64 --platform=linux

# --- Assemble release directory --------------------------------------------
# Layout matters for the bundled CLI: src/consts.ts derives rootDir from
# __dirname ("out/cli" -> bundle root), and resolveWscRoot walks up from
# __dirname looking for wsc/product/Makefile. So the CLI lives at
# out/cli/gb-studio-cli.js and the staged wsc/src/appData trees sit at the
# bundle root, letting the extracted bundle run standalone (outside the
# dev tree) instead of ENOENT-ing on appData/engine/engine.json etc.
echo "Assembling $DIST ..."
rm -rf "$DIST"
mkdir -p "$DIST"
cp -r "$PACKAGED_DIR" "$DIST/"

mkdir -p "$DIST/out/cli"
cp -r out/cli/. "$DIST/out/cli/"

printf '#!/bin/sh\nexec node "$(dirname "$0")/out/cli/gb-studio-cli.js" "$@"\n' > "$DIST/gb-studio-cli"
chmod +x "$DIST/gb-studio-cli"

cp -r build-resources/wsc build-resources/src build-resources/appData "$DIST"/
# buildRunner reads tools_version via consts buildToolsRoot ($DIST/buildTools).
if [[ -d buildTools ]]; then
    cp -r buildTools "$DIST"/
fi
mkdir -p "$DIST/appData/engine" "$DIST/src/lib"
cp appData/engine/engine.json "$DIST/appData/engine/engine.json"
cp -r src/lib/events "$DIST/src/lib/events"

# The webpack CLI bundle externalizes `electron`, and some module requires
# it at load time; under plain node in the dev tree that resolves to the
# electron binary-path string, but a standalone bundle has no node_modules
# at all. This stub lets the CLI load (destructured props are undefined,
# same as the dev string case; doctor/make:wsc paths never call Electron
# APIs). The editor is unaffected — it ships in its own Electron bundle.
mkdir -p "$DIST/node_modules/electron"
printf '{"name":"electron","version":"0.0.0-stub","main":"index.js"}\n' > "$DIST/node_modules/electron/package.json"
cat > "$DIST/node_modules/electron/index.js" <<'EOF'
// Stub for the bundled CLI running under plain node: the real electron
// module only exists inside the Electron runtime. Exporting an empty
// object means destructured properties are undefined, matching dev,
// where require("electron") under plain node yields a string path.
module.exports = {};
EOF

cp build/bundle-install-wonderful.sh "$DIST/install-wonderful.sh"
chmod +x "$DIST/install-wonderful.sh"

cat > "$DIST/RUNNING.txt" <<'EOF'
GB Studio (ws-studio) - Linux x64 release bundle
================================================

Run the editor:
  ./GB Studio-linux-x64/gb-studio

WonderSwan Color builds need the Wonderful toolchain at /opt/wonderful
(upstream Wonderful binaries hardcode that prefix). If you don't have it,
install the copy bundled with this release first:

  sudo ./install-wonderful.sh

This copies ./wonderful/ into /opt/wonderful. It refuses to overwrite an
existing install unless you pass --force. Without it, WonderSwan exports
fail with a missing-toolchain error; GB Studio's other targets still work.

CLI:
  ./gb-studio-cli doctor                 # check toolchain + build/smoke-test a fixture project
  ./gb-studio-cli doctor --toolchain /opt/wonderful
  ./gb-studio-cli make:wsc <project.gbsproj> <destination.wsc>

Licences:
  GB Studio/ws-studio is free software under the GPL (see the upstream
  project for the exact licence text/version).
  The bundled Wonderful toolchain is free software under the GPL as well;
  upstream: https://wonderful.asie.pl and
  https://codeberg.org/asie/WonderfulToolchain

Note: on first Play, the Mesen emulator is downloaded automatically
(requires internet; stored under your GB Studio app-data directory,
e.g. ~/.config/GB Studio).
EOF

# --- Bundle Wonderful ------------------------------------------------------
if [[ "${SKIP_WONDERFUL_BUNDLE:-}" == "1" ]]; then
    echo "SKIP_WONDERFUL_BUNDLE=1; not bundling the Wonderful toolchain."
else
    echo "Bundling Wonderful toolchain into $DIST/wonderful ..."
    build/install-wonderful.sh "$PWD/$DIST/wonderful"
fi

# --- Tarball ---------------------------------------------------------------
echo "Creating dist/gb-studio-$VERSION-linux-x64.tar.gz ..."
tar -czf "dist/gb-studio-$VERSION-linux-x64.tar.gz" -C dist "gb-studio-$VERSION-linux-x64"

echo
echo "Sizes:"
du -sh "$DIST" "dist/gb-studio-$VERSION-linux-x64.tar.gz"
echo
echo "Top level of $DIST:"
ls -la "$DIST"
echo
echo "Release tarball: $PWD/dist/gb-studio-$VERSION-linux-x64.tar.gz"
