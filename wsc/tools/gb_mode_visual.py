#!/usr/bin/env python3
"""GB-compatible WSC mode visual check.

Runs the 160 px logical screen (centred in the 224 px display) at several
engine frames.  Every pixel outside the logical 160x144 rectangle must be the
plain border colour, including frames where the player walks, the camera
scrolls and actors sit at the left/right edges.  The final walking frame is
also compared with the normal 160 px scene reference.

The border colour is the scene's background palette colour 0, which the HAL
uses for the border tile (see hal_wsc.c).
"""

import argparse
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
WSC = HERE.parent
ROOT = WSC.parent
BUILD = WSC / "build"
sys.path.insert(0, str(HERE))

import boot_oracle as boot  # noqa: E402
import gbdiff as g  # noqa: E402
import ref_render  # noqa: E402
import vertical_visual as vv  # noqa: E402

WSRUN = BUILD / "wsrun"
CORE = BUILD / "mednafen_wswan_libretro.so"
ROM = WSC / "gamerom" / "gamerom.wsc"
ELF = WSC / "gamerom" / "build" / "gamerom.elf"
EXPORT = BUILD / "export"
PROJECT = ROOT / "appData" / "templates" / "gbs2"
WORKDIR = BUILD / "gb-mode"

PHYSICAL_W = 224
PHYSICAL_H = 144
LOGICAL_W = 160
LOGICAL_X = (PHYSICAL_W - LOGICAL_W) // 2

BOOT_TOWN_WALK = 2
BOOT_C17_EDGE = 9


class BorderError(Exception):
    pass


def run_frame(tag, boot_id, frames, input_path=None, marker=None):
    WORKDIR.mkdir(parents=True, exist_ok=True)
    raw = WORKDIR / (tag + ".rgb")
    ram = WORKDIR / (tag + ".ram")
    argv = [
        str(WSRUN), "--core", str(CORE), "--rom", str(ROM),
        "--boot-id", str(boot_id), "--screen-width", str(LOGICAL_W),
        "--frames", str(frames), "--raw", str(raw), "--ram", str(ram),
    ]
    if input_path is not None:
        argv.extend(["--input", str(input_path)])
    if marker is not None:
        address, value = marker
        argv.extend(["--marker", "{}:1:{}".format(address, value),
                     "--marker-timeout", "600"])
    proc = subprocess.run(argv, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE, text=True)
    if proc.returncode != 0:
        detail = (proc.stderr or proc.stdout).strip().splitlines()
        raise BorderError("wsrun {} failed: {}".format(
            tag, detail[-1] if detail else "exit {}".format(proc.returncode)))
    return raw.read_bytes(), ram.read_bytes()


def check_border(raw, expected, tag, frame):
    stride = PHYSICAL_W * 3
    for y in range(PHYSICAL_H):
        for x in list(range(LOGICAL_X)) + list(
                range(LOGICAL_X + LOGICAL_W, PHYSICAL_W)):
            got = tuple(raw[y * stride + x * 3:y * stride + x * 3 + 3])
            if got != expected:
                raise BorderError(
                    "{} frame {}: border pixel ({}, {}) is {} not {}".format(
                        tag, frame, x, y, got, expected))


def inside_crop(raw):
    out = bytearray(LOGICAL_W * PHYSICAL_H * 3)
    for y in range(PHYSICAL_H):
        src = y * PHYSICAL_W * 3 + LOGICAL_X * 3
        dst = y * LOGICAL_W * 3
        out[dst:dst + LOGICAL_W * 3] = raw[src:src + LOGICAL_W * 3]
    return bytes(out)


def walk_reference(ram_path, out_path):
    argv = [
        sys.executable, str(HERE / "walk_oracle.py"),
        "--scene", "scene_sample_town",
        "--start-x", "112", "--start-y", "328",
        "--frames", "116",
        "--input", str(WSC / "tests" / "walk-free" / "input.txt"),
        "--screen-width", str(LOGICAL_W),
        "--wsc-ram", str(ram_path), "--wsc-elf", str(ELF),
        "--out", str(out_path),
    ]
    proc = subprocess.run(argv, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE, text=True)
    if proc.returncode != 0:
        detail = (proc.stderr or proc.stdout).strip().splitlines()
        raise BorderError("walk reference failed: {}".format(
            detail[-1] if detail else "exit {}".format(proc.returncode)))
    return out_path.read_bytes()


def main(argv=None):
    global WORKDIR
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--workdir", default=str(WORKDIR))
    args = parser.parse_args(argv)
    WORKDIR = Path(args.workdir)

    try:
        symbols = g.wsc_symbols(ELF)
        marker = symbols["wsc_test_marker"]
        export = boot.ExportData(EXPORT)
        scene = export.scene("scene_sample_town")
        palette = export.palette(scene["palette"])
        border = ref_render.convert_palette(palette[0])

        failures = 0

        # The C17 edge scene puts actors on/over the left and right screen
        # edges while the camera moves.  Sample a few frames across the move.
        for frame in (20, 40, 70, 90):
            raw, _ram = run_frame("edge-{}".format(frame), BOOT_C17_EDGE,
                                  frame, marker=(marker, 2))
            try:
                check_border(raw, border, "edge", frame)
                print("PASS gb-mode border edge frame {}".format(frame))
            except BorderError as exc:
                failures += 1
                print("FAIL gb-mode {}".format(exc))

        # Walk the player with the existing input; the camera scrolls and the
        # town actor updates.  Every sample checks the border, and the final
        # frame's logical area is compared with the 160 px reference.
        input_path = WSC / "tests" / "walk-free" / "input.txt"
        frames = (40, 80, 117)
        ram_path = None
        final_raw = None
        for frame in frames:
            raw, ram = run_frame("walk-{}".format(frame), BOOT_TOWN_WALK,
                                 frame, input_path=input_path,
                                 marker=(marker, 1))
            try:
                check_border(raw, border, "walk", frame)
                print("PASS gb-mode border walk frame {}".format(frame))
            except BorderError as exc:
                failures += 1
                print("FAIL gb-mode {}".format(exc))
            if frame == frames[-1]:
                final_raw = raw
                ram_path = WORKDIR / "walk-{}.ram".format(frame)

        if final_raw is not None and ram_path is not None:
            ref_path = WORKDIR / "walk-reference.rgb"
            reference = walk_reference(ram_path, ref_path)
            try:
                vv.compare_frames(inside_crop(final_raw), reference,
                                  LOGICAL_W, "walk inside")
                print("PASS gb-mode inside walk frame 117")
            except vv.VisualError as exc:
                failures += 1
                print("FAIL gb-mode {}".format(exc))
    except (BorderError, boot.OracleError, g.OracleError, OSError,
            KeyError, ValueError) as exc:
        print("gb_mode_visual: {}".format(exc), file=sys.stderr)
        return 2

    if failures:
        print("FAIL gb-mode: {} check(s) failed".format(failures))
        return 1
    print("PASS gb-mode")
    return 0


if __name__ == "__main__":
    sys.exit(main())
