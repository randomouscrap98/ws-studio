#!/usr/bin/env bash
#
# Reproducibility check: build the gamerom twice from a clean tree and
# require the two .wsc files to be byte-identical. wf-wswantool used to
# reorder equal-sized sections every run; see wsc/toolchain/wswantool-patch.
set -euo pipefail

SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
WSC_DIR=$(cd "${SCRIPT_DIR}/.." && pwd)
GAMEROM_DIR="${WSC_DIR}/gamerom"
ROM="${GAMEROM_DIR}/gamerom.wsc"
BUILD_ROOT="${WSC_DIR}/build/reproducible"

fail() {
    echo "FAIL reproducible: $*"
    exit 1
}

build_once() {
    local name=$1
    local log="${BUILD_ROOT}/${name}.log"
    # `clean all` removes the generated tree and the image, then rebuilds
    # both from the project's export.
    if ! make -C "$GAMEROM_DIR" clean all >"$log" 2>&1; then
        cat "$log"
        fail "gamerom build (${name}) failed"
    fi
    cp "$ROM" "${BUILD_ROOT}/${name}.wsc"
    echo "  ${name}: $(md5sum "${BUILD_ROOT}/${name}.wsc" | cut -d' ' -f1)"
}

rm -rf "$BUILD_ROOT"
mkdir -p "$BUILD_ROOT"

build_once first
build_once second

if ! cmp -s "${BUILD_ROOT}/first.wsc" "${BUILD_ROOT}/second.wsc"; then
    fail "two clean gamerom builds differ"
fi

# Two fresh make:wsc builds of the bundled sample: covers the compiler too
# (resource load-time stamps once leaked into the save signature).
PROJECT="${WSC_DIR}/../appData/templates/gbs2/project.gbsproj"
for name in product-a product-b; do
    if ! "${SCRIPT_DIR}/build_product.sh" "$PROJECT" "${BUILD_ROOT}/${name}.wsc" \
        "${BUILD_ROOT}/${name}-state" >"${BUILD_ROOT}/${name}.log" 2>&1; then
        cat "${BUILD_ROOT}/${name}.log"
        fail "make:wsc build (${name}) failed"
    fi
    echo "  ${name}: $(md5sum "${BUILD_ROOT}/${name}.wsc" | cut -d' ' -f1)"
done
if ! cmp -s "${BUILD_ROOT}/product-a.wsc" "${BUILD_ROOT}/product-b.wsc"; then
    fail "two fresh make:wsc builds differ"
fi

echo "PASS reproducible: clean gamerom builds are byte-identical ($(md5sum \
    "${BUILD_ROOT}/first.wsc" | cut -d' ' -f1)); make:wsc builds identical"
