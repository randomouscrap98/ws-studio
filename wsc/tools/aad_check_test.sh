#!/usr/bin/env bash
# Prove that the AAD/AAM guard fails on a planted AAD 5 and accepts AAD 10.
set -euo pipefail

WSC_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
TOOLCHAIN=${WONDERFUL_TOOLCHAIN:-/opt/wonderful}
CC=${CC:-$TOOLCHAIN/toolchain/gcc-ia16-elf/bin/ia16-elf-gcc}
PYTHON=${PYTHON:-python3}
BUILD=${AAD_TEST_DIR:-"$WSC_DIR/build/aad-check-test"}
CHECK="$WSC_DIR/tools/aad_check.py"

rm -rf "$BUILD"
mkdir -p "$BUILD"

CFLAGS=(-std=gnu11 -march=v30mz -mtune=v30mz -mregparmcall -mcmodel=medium
        -msegelf -O2 -ffreestanding)

cat > "$BUILD/planted.c" <<'EOF'
void planted(void) {
    __asm__ __volatile__(".byte 0xd5, 0x05");
}
EOF

cat > "$BUILD/clean.c" <<'EOF'
void clean(void) {
    __asm__ __volatile__(".byte 0xd5, 0x0a\n.byte 0xd4, 0x0a");
}
EOF

"$CC" "${CFLAGS[@]}" -c -o "$BUILD/planted.o" "$BUILD/planted.c"
"$CC" "${CFLAGS[@]}" -c -o "$BUILD/clean.o" "$BUILD/clean.c"

if "$PYTHON" "$CHECK" "$BUILD/planted.o" > "$BUILD/planted.log" 2>&1; then
    echo "FAIL aad-check-test: planted AAD 5 was accepted" >&2
    cat "$BUILD/planted.log" >&2
    exit 1
fi
grep -q 'aad.*\$0x5' "$BUILD/planted.log" || {
    echo "FAIL aad-check-test: planted AAD 5 was not reported" >&2
    cat "$BUILD/planted.log" >&2
    exit 1
}

"$PYTHON" "$CHECK" "$BUILD/clean.o"
echo "PASS aad-check-test: planted AAD 5 rejected, AAD/AAM 10 accepted"
