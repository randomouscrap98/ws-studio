#!/usr/bin/env bash
# Fetch and build the pinned SameBoy Game Boy libretro core.
set -euo pipefail

# Pinned core commit (https://github.com/libretro/SameBoy).
PINNED_COMMIT=aa158a889a48b538a0302873704a34577c8eb67d
CORE_REPO=https://github.com/libretro/SameBoy.git

SCRIPT_DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
ROOT=$(cd "$SCRIPT_DIR/../../.." && pwd)
BUILD="$ROOT/wsc/build"
SRC="$BUILD/sameboy"
DEST="$BUILD/sameboy_libretro.so"
SRC_SO="$SRC/libretro/sameboy_libretro.so"

mkdir -p "$BUILD"

if [ ! -d "$SRC/.git" ]; then
    if [ -e "$SRC" ]; then
        echo "error: $SRC exists but is not a git checkout" >&2
        exit 1
    fi
    git clone "$CORE_REPO" "$SRC"
fi

if ! git -C "$SRC" cat-file -e "$PINNED_COMMIT^{commit}" 2>/dev/null; then
    git -C "$SRC" fetch origin
fi

if [ "$(git -C "$SRC" rev-parse HEAD)" != "$PINNED_COMMIT" ]; then
    git -C "$SRC" checkout --detach "$PINNED_COMMIT"
fi

# SameBoy emulates Game Boy key contact bounce by default. Bounce holds a
# released key for a pseudo-randomised number of frames, so an input edge can
# reach the emulated program one or more game ticks late. wsrun applies the
# input script per retro_run, so that would make the GB and WSC input phases
# differ (the WSC core has no bounce). The differential oracle needs input
# changes on an exact tick, so disable bounce in the libretro frontend. This
# is a local test-harness patch on top of the pinned commit above; it does not
# change emulation timing or anything except key readback.
LIBRETRO_C="$SRC/libretro/libretro.c"
if ! grep -q 'GB_set_emulate_joypad_bouncing' "$LIBRETRO_C"; then
    python3 - "$LIBRETRO_C" <<'PY'
import sys
from pathlib import Path
path = Path(sys.argv[1])
text = path.read_text()
old = """        init_for_current_model(i);
        GB_load_rom_from_buffer(&gameboy[i], content_data, content_size);
    }"""
new = """        init_for_current_model(i);
        GB_load_rom_from_buffer(&gameboy[i], content_data, content_size);
        GB_set_emulate_joypad_bouncing(&gameboy[i], false);
    }"""
if text.count(old) != 2:
    raise SystemExit("fetch-gb-core: expected 2 load sites in libretro.c")
path.write_text(text.replace(old, new))
PY
fi

# wsrun's APU oracle needs every NRxx write with the hUGE driver tick it
# belongs to.  SameBoy has a write-memory callback; this block installs one
# only when wsrun asks (so normal runs pay nothing) and exposes the ring to
# the front end.  The driver's own ``counter`` byte in WRAM marks the end of
# each hUGE_dosound call and is zeroed by hUGE_init.  This is a local
# test-harness patch on top of the pinned commit.
if ! grep -q 'ws_apu_trace_enable' "$LIBRETRO_C"; then
    python3 - "$LIBRETRO_C" <<'PY'
import sys
from pathlib import Path
path = Path(sys.argv[1])
text = path.read_text()
anchor = "GB_gameboy_t gameboy[2];\n"
block = r"""
/* ---- wsrun APU write trace (local test instrumentation) ---- */
#define WS_APU_LOG_SIZE 16384
typedef struct {
    uint16_t group;
    uint8_t reg;
    uint8_t value;
} ws_apu_entry_t;

static ws_apu_entry_t ws_apu_log[WS_APU_LOG_SIZE];
static unsigned ws_apu_head, ws_apu_tail;
static unsigned ws_apu_counter_addr;
static unsigned ws_apu_init_addr;
static unsigned ws_apu_dosound_addr;
static uint16_t ws_apu_group;
static bool ws_apu_active;

static void ws_apu_push(uint8_t reg, uint8_t value)
{
    unsigned next = (ws_apu_head + 1) % WS_APU_LOG_SIZE;
    if (next == ws_apu_tail)
        return; /* The front end drains every frame; this cannot happen. */
    ws_apu_log[ws_apu_head].group = ws_apu_group;
    ws_apu_log[ws_apu_head].reg = reg;
    ws_apu_log[ws_apu_head].value = value;
    ws_apu_head = next;
}

static bool ws_apu_write_cb(GB_gameboy_t *gb, uint16_t addr, uint8_t value)
{
    (void)gb;
    if (!ws_apu_active)
        return true;

    if (addr == ws_apu_counter_addr) {
        /* The counter is written from hUGE_dosound's tick_time (end of a
         * driver call, including its 8-bit wrap) and from hUGE_init's fill
         * loop.  The PC tells the two apart. */
        if (value == 0 && gb->pc >= ws_apu_init_addr &&
            gb->pc < ws_apu_dosound_addr) {
            ws_apu_group++;
            ws_apu_push(0xFE, 0);
        } else {
            ws_apu_group++;
        }
        return true;
    }
    if (addr >= 0xFF10 && addr <= 0xFF3F)
        ws_apu_push((uint8_t)(addr - 0xFF10), value);
    return true;
}

void ws_apu_trace_enable(unsigned counter_addr, unsigned init_addr,
                         unsigned dosound_addr)
{
    ws_apu_counter_addr = counter_addr;
    ws_apu_init_addr = init_addr;
    ws_apu_dosound_addr = dosound_addr;
    ws_apu_head = ws_apu_tail = 0;
    ws_apu_group = 0;
    ws_apu_active = true;
    GB_set_write_memory_callback(&gameboy[0], ws_apu_write_cb);
}

void ws_apu_trace_disable(void)
{
    ws_apu_active = false;
    GB_set_write_memory_callback(&gameboy[0], NULL);
}

unsigned ws_apu_trace_drain(ws_apu_entry_t *out, unsigned max)
{
    unsigned count = 0;
    while (ws_apu_tail != ws_apu_head && count < max) {
        out[count++] = ws_apu_log[ws_apu_tail];
        ws_apu_tail = (ws_apu_tail + 1) % WS_APU_LOG_SIZE;
    }
    return count;
}
"""
if text.count(anchor) != 1:
    raise SystemExit("fetch-gb-core: expected one gameboy[] declaration")
path.write_text(text.replace(anchor, anchor + block))
PY
fi

# The libretro version script hides everything except retro_*.  Export the
# APU hook so wsrun can dlsym it.
LINK_T="$SRC/libretro/link.T"
if ! grep -q 'ws_apu_trace_' "$LINK_T"; then
    python3 - "$LINK_T" <<'PY'
import sys
from pathlib import Path
path = Path(sys.argv[1])
text = path.read_text()
old = "   global: retro_*;\n"
new = "   global: retro_*; ws_apu_trace_*;\n"
if old not in text:
    raise SystemExit("fetch-gb-core: unexpected link.T")
path.write_text(text.replace(old, new))
PY
fi

# SameBoy's boot-ROM Makefile rules call hexdump(1), which is not installed in
# the container. The shim implements just the one -e format those rules use.
BIN="$BUILD/gb-bin"
mkdir -p "$BIN"
ln -sf "$SCRIPT_DIR/sameboy-hexdump" "$BIN/hexdump"

# make is cheap when everything is up to date, and rebuilds only what changed.
PATH="$BIN:$PATH" make -C "$SRC/libretro" -j"$(nproc)"

if [ ! -f "$DEST" ] || ! cmp -s "$SRC_SO" "$DEST"; then
    cp "$SRC_SO" "$DEST"
fi
