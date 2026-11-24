#!/usr/bin/env python3
"""Measure the WSC per-character text print cost.

Boots the gamerom's C38 cost scene (boot id 25), which prints a 224-character
instant text ten times, and reports the emulator frames between the start and
completion markers.  Run it once on the wrapping engine and once with
runtime wrapping disabled to get the before/after delta.

The WSC CPU runs at 3.072 MHz and the core's vblank is 75.47 Hz, so one
emulator frame is about 40,704 CPU cycles.

Usage: wsc/tools/text_cost.py [--label NAME]
"""

import argparse
import re
import struct
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
WSC = HERE.parent
ROOT = WSC.parent
BUILD = WSC / "build"

WSRUN = BUILD / "wsrun"
CORE = BUILD / "mednafen_wswan_libretro.so"
ROM = WSC / "gamerom" / "gamerom.wsc"
ELF = WSC / "gamerom" / "build" / "gamerom.elf"

BOOT_ID = 25
CHARS = 224
REPEATS = 10
CYCLES_PER_FRAME = 40704  # 3.072 MHz / 75.47 Hz


class CostError(Exception):
    pass


def tool(name):
    import os
    toolchain = Path(os.environ.get("WONDERFUL_TOOLCHAIN", "/opt/wonderful"))
    path = toolchain / "toolchain" / "gcc-ia16-elf" / "bin" / ("ia16-elf-" + name)
    if not path.is_file():
        raise CostError("cannot find {} (set WONDERFUL_TOOLCHAIN)".format(path))
    return path


def symbol_address(elf, symbol):
    output = subprocess.run(
        [str(tool("objdump")), "-t", str(elf)],
        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, check=True,
    ).stdout
    for line in output.splitlines():
        if "\t" not in line:
            continue
        left, right = line.split("\t", 1)
        left_fields = left.split()
        right_fields = right.split(None, 1)
        if len(left_fields) < 3 or len(right_fields) != 2:
            continue
        if right_fields[1].split(".")[-1] == symbol:
            return int(left_fields[0], 16) & 0xFFFF
    raise CostError("symbol {} not found in {}".format(symbol, elf))


def run_cost(label):
    if not WSRUN.is_file() or not CORE.is_file() or not ROM.is_file():
        raise CostError("build the gamerom and wsrun first")
    marker = symbol_address(ELF, "wsc_test_marker")
    watch = BUILD / "text-cost.watch"
    argv = [
        str(WSRUN), "--core", str(CORE), "--rom", str(ROM),
        "--boot-id", str(BOOT_ID), "--screen-width", "224",
        "--frames", "20000",
        "--marker", "{}:1:1".format(marker),
        "--tick", "{}:1".format(symbol_address(ELF, "game_time")),
        "--max-ticks", "2000",
        "--watch", "{}:1".format(marker),
        "--watch-out", str(watch),
    ]
    try:
        subprocess.run(argv, check=True, stdout=subprocess.PIPE,
                       stderr=subprocess.PIPE)
    except subprocess.CalledProcessError as exc:
        raise CostError("wsrun failed: {}".format(
            exc.stderr.decode(errors="replace")[-400:])) from exc
    data = watch.read_bytes()
    if len(data) < 24 or data[:8] != b"GBWATCH\x00":
        raise CostError("{} is not a wsrun watch file".format(watch))
    count = struct.unpack("<I", data[20:24])[0]
    records = [struct.unpack("<II", data[24 + i * 8:32 + i * 8])
               for i in range(count)]
    for frame, value in records:
        if value == 2:
            frames = frame
            break
    else:
        raise CostError("completion marker not seen")
    chars = CHARS * REPEATS
    print("{}: {} frames for {} characters ({:.2f} frames/char, "
          "~{:.0f} cycles/char)".format(
              label, frames, chars, frames / chars,
              frames * CYCLES_PER_FRAME / chars))
    return frames


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--label", default="wrap")
    args = parser.parse_args(argv)
    try:
        run_cost(args.label)
    except (CostError, OSError) as exc:
        print("text_cost: {}".format(exc), file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
