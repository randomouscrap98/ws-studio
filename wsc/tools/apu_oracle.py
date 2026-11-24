#!/usr/bin/env python3
"""Compare the C hUGE port's virtual APU writes with the GB driver.

GB writes are captured from the SameBoy libretro core by wsrun's APU trace
hook; WSC writes come from the port's RAM log.  Both sides label each write
with the hUGE driver tick it belongs to, and a marker (reg 0xFE) is written
when hUGE_init starts a song.  The comparison starts at a chosen song marker
and walks the write lists in order.

Usage:
    apu_oracle.py --config wsc/oracle/apu/outside.json
    apu_oracle.py --all
"""

import argparse
import concurrent.futures
import json
import os
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import gbdiff  # noqa: E402

APU_MAGIC = b"GBOAPU\x00\x00"
APU_VERSION = 1
APU_MARKER = 0xFE
APU_LOG_SIZE = 1024


class ApuError(Exception):
    pass


def load_trace(path):
    try:
        data = Path(path).read_bytes()
    except OSError as exc:
        raise ApuError("cannot read {}: {}".format(path, exc)) from exc
    if len(data) < 12 or data[:8] != APU_MAGIC:
        raise ApuError("{} is not a wsrun APU trace".format(path))
    import struct

    (version,) = struct.unpack("<I", data[8:12])
    if version != APU_VERSION:
        raise ApuError("unsupported APU trace version {}".format(version))
    records = []
    offset = 12
    while offset < len(data):
        if offset + 12 > len(data):
            raise ApuError("truncated APU trace in {}".format(path))
        group, engine_tick, count = struct.unpack("<III", data[offset:offset + 12])
        offset += 12
        if offset + count * 2 > len(data):
            raise ApuError("truncated APU writes in {}".format(path))
        pairs = [(data[offset + 2 * i], data[offset + 2 * i + 1])
                 for i in range(count)]
        offset += count * 2
        records.append({"group": group, "engine_tick": engine_tick,
                        "pairs": pairs})
    return records


def marker_indices(records):
    return [i for i, record in enumerate(records)
            if any(reg == APU_MARKER for reg, _value in record["pairs"])]


def choose_start(records, selector):
    markers = marker_indices(records)
    if not markers:
        raise ApuError("APU trace has no song marker")
    if selector == "last":
        return markers[-1], markers
    try:
        index = int(selector)
    except (TypeError, ValueError) as exc:
        raise ApuError("invalid startMarker {!r}".format(selector)) from exc
    if index < 0 or index >= len(markers):
        raise ApuError("startMarker {} but only {} markers".format(
            index, len(markers)))
    return markers[index], markers


def reg_name(reg):
    names = {
        0x00: "NR10", 0x01: "NR11", 0x02: "NR12", 0x03: "NR13",
        0x04: "NR14", 0x06: "NR21", 0x07: "NR22", 0x08: "NR23",
        0x09: "NR24", 0x0A: "NR30", 0x0B: "NR31", 0x0C: "NR32",
        0x0D: "NR33", 0x0E: "NR34", 0x10: "NR41", 0x11: "NR42",
        0x12: "NR43", 0x13: "NR44", 0x14: "NR50", 0x15: "NR51",
        0x16: "NR52", APU_MARKER: "SONG_MARKER",
    }
    if 0x20 <= reg <= 0x2F:
        return "WAVE[{}]".format(reg - 0x20)
    return names.get(reg, "reg[0x{:02X}]".format(reg))


def compare_stop_by_cut(gb, wsc, gb_markers, wsc_markers):
    """Compare the change/stop route up to the frame-scripted stop.

    Both platforms now tick the driver at 64 Hz wall-clock, but EVENT_WAIT
    counts engine frames, and the WSC frame clock is 75.47 Hz against the
    GB's 59.73 Hz.  The WSC stop therefore lands on an earlier song tick.
    The per-driver-tick write streams still have to be identical up to that
    point, and both must end with the same eight-write music-stop cut.
    """
    if not gb or not wsc:
        return {"ok": False, "kind": "empty", "groups": 0, "writes": 0}
    gb_cut = len(gb) - 1
    wsc_cut = len(wsc) - 1

    def is_cut(record):
        regs = {reg for reg, value in record["pairs"] if value == 0}
        retrigger = {(reg, value) for reg, value in record["pairs"]
                     if value == 0xC0}
        return (0x02 in regs and 0x07 in regs and 0x0C in regs and
                0x11 in regs and len(retrigger) >= 3 and
                any(reg == 0x15 and value == 0xFF
                    for reg, value in record["pairs"]))

    if not is_cut(gb[gb_cut]) or not is_cut(wsc[wsc_cut]):
        return {"ok": False, "kind": "no-cut", "groups": 0, "writes": 0,
                "gb_last": gb[gb_cut]["pairs"],
                "wsc_last": wsc[wsc_cut]["pairs"]}

    prefix = min(gb_cut, wsc_cut)
    writes = 0
    for index in range(prefix):
        left = gb[index]
        right = wsc[index]
        writes += sum(1 for reg, _value in left["pairs"]
                      if reg != APU_MARKER)
        if left["pairs"] != right["pairs"]:
            for pair_index, (a, b) in enumerate(zip(left["pairs"],
                                                    right["pairs"])):
                if a != b:
                    return {"ok": False, "kind": "diverged", "groups": index,
                            "driver_tick": left["group"], "pair": pair_index,
                            "gb": a, "wsc": b, "writes": writes}
            return {"ok": False, "kind": "count", "groups": index,
                    "driver_tick": left["group"],
                    "pair": min(len(left["pairs"]), len(right["pairs"])),
                    "gb": ("count", len(left["pairs"]), left["pairs"]),
                    "wsc": ("count", len(right["pairs"]), right["pairs"]),
                    "writes": writes}

    if gb[gb_cut]["pairs"] != wsc[wsc_cut]["pairs"]:
        return {"ok": False, "kind": "cut-mismatch", "groups": prefix,
                "writes": writes, "gb_last": gb[gb_cut]["pairs"],
                "wsc_last": wsc[wsc_cut]["pairs"]}

    return {"ok": True, "kind": "stop-by-cut", "groups": prefix,
            "writes": writes, "gb_remaining": gb_cut - prefix,
            "wsc_remaining": wsc_cut - prefix,
            "cut": wsc[wsc_cut]["pairs"],
            "gb_markers": len(gb_markers), "wsc_markers": len(wsc_markers),
            "gb_start_group": gb[0]["group"],
            "wsc_start_group": wsc[0]["group"],
            "gb_groups": len(gb), "wsc_groups": len(wsc),
            "last_gb": gb[gb_cut]["pairs"],
            "last_wsc": wsc[wsc_cut]["pairs"]}


def compare(config, gb, wsc):
    start_selector = config.get("startMarker", "last")
    gb_start, gb_markers = choose_start(gb, start_selector)
    wsc_start, wsc_markers = choose_start(wsc, start_selector)
    gb = gb[gb_start:]
    wsc = wsc[wsc_start:]

    if config.get("stopBy") == "cut":
        return compare_stop_by_cut(gb, wsc, gb_markers, wsc_markers)

    limit = int(config.get("apuTicks", 0))
    available = min(len(gb), len(wsc))
    count = available if limit <= 0 else limit
    if count <= 0:
        raise ApuError("no song groups to compare")
    if available < count:
        raise ApuError(
            "only {} comparable song groups (wanted {})".format(available,
                                                                count))

    compared_writes = 0
    for index in range(count):
        left = gb[index]
        right = wsc[index]
        compared_writes += sum(1 for reg, _value in left["pairs"]
                               if reg != APU_MARKER)
        if left["pairs"] != right["pairs"]:
            for pair_index, (a, b) in enumerate(zip(left["pairs"],
                                                    right["pairs"])):
                if a != b:
                    return {
                        "ok": False,
                        "group": index,
                        "driver_tick": left["group"],
                        "pair": pair_index,
                        "gb": a,
                        "wsc": b,
                        "writes": compared_writes,
                    }
            return {
                "ok": False,
                "group": index,
                "driver_tick": left["group"],
                "pair": min(len(left["pairs"]), len(right["pairs"])),
                "gb": ("count", len(left["pairs"]), left["pairs"]),
                "wsc": ("count", len(right["pairs"]), right["pairs"]),
                "writes": compared_writes,
            }

    return {
        "ok": True,
        "groups": count,
        "writes": compared_writes,
        "gb_markers": len(gb_markers),
        "wsc_markers": len(wsc_markers),
        "gb_start_group": gb[0]["group"],
        "wsc_start_group": wsc[0]["group"],
        "gb_groups": len(gb),
        "wsc_groups": len(wsc),
        "last_gb": gb[count - 1]["pairs"],
        "last_wsc": wsc[count - 1]["pairs"],
    }


def run_config(path, verbose=False):
    try:
        config = json.loads(Path(path).read_text())
    except (OSError, json.JSONDecodeError) as exc:
        raise ApuError("cannot read config {}: {}".format(path, exc)) from exc

    workdir = gbdiff.ensure_dir(gbdiff.BUILD / "apu" / config["name"])
    gbdiff.ensure_wsrun()
    gbdiff.ensure_gb_core()
    variant = gbdiff.load_variant(config)
    if variant:
        wsc_rom, wsc_elf = gbdiff.ensure_variant_wsc_rom(variant)
    else:
        gbdiff.ensure_wsc_rom()
        wsc_rom, wsc_elf = gbdiff.WSC_ROM, gbdiff.WSC_ELF

    build_config = {"name": config["name"], "gb": config["gb"]}
    rom, noi = gbdiff.prepare_gb_project(build_config, workdir, variant)
    gb_symbols = gbdiff.parse_noi(noi)
    wsc_symbols = gbdiff.wsc_symbols(wsc_elf)

    try:
        counter = gb_symbols["_hUGE_mute_mask"] + 1
        init = gb_symbols["_hUGE_init"]
        dosound = gb_symbols["_hUGE_dosound"]
        head = wsc_symbols["huge_apu_log_head"]
        ring = wsc_symbols["huge_apu_log"]
    except KeyError as exc:
        raise ApuError("missing APU trace symbol {}".format(exc)) from exc

    frames = int(config.get("frames", 2600))
    gb_trace = workdir / "gb.apu"
    wsc_trace = workdir / "wsc.apu"
    gbdiff.run([
        gbdiff.WSRUN, "--core", gbdiff.GB_CORE, "--rom", rom,
        "--frames", str(frames),
        "--apu-trace", gb_trace,
        "--apu-counter", "{}:{}:{}".format(counter, init, dosound),
    ], what="GB APU trace")
    gbdiff.run([
        gbdiff.WSRUN, "--core", gbdiff.WSC_CORE, "--rom", wsc_rom,
        "--boot-id", str(config["wsc"]["bootId"]),
        "--frames", str(frames),
        "--apu-trace", wsc_trace,
        "--apu-head", str(head),
        "--apu-ring", "{}:{}".format(ring, APU_LOG_SIZE),
    ], what="WSC APU trace")

    gb = load_trace(gb_trace)
    wsc = load_trace(wsc_trace)
    result = compare(config, gb, wsc)
    if result.get("kind") == "stop-by-cut" and result["ok"]:
        if verbose:
            print("  markers GB {}, WSC {} (GB groups {}, WSC groups {})".format(
                result["gb_markers"], result["wsc_markers"],
                result["gb_groups"], result["wsc_groups"]))
        print("  {}: {} song ticks compared before the stop, {} writes; "
              "GB had {} more music ticks after the WSC frame-based stop; "
              "both cut with {}".format(
                  config["name"], result["groups"], result["writes"],
                  result["gb_remaining"] - result["wsc_remaining"],
                  ", ".join("{}={:02X}".format(reg_name(r), v)
                            for r, v in result["cut"])))
        return result
    if not result["ok"]:
        if result.get("kind") in ("no-cut", "cut-mismatch"):
            raise ApuError("{}: {}".format(config["name"], result["kind"]))
        pair_index = result["pair"]
        gb_pair = result["gb"]
        wsc_pair = result["wsc"]
        if gb_pair[0] == "count":
            detail = ("writes {} vs {}".format(gb_pair[1], wsc_pair[1]))
        else:
            detail = "{}: GB={} WSC={}".format(
                reg_name(gb_pair[0]),
                "{} (0x{:02X})".format(gb_pair[1], gb_pair[1]),
                "{} (0x{:02X})".format(wsc_pair[1], wsc_pair[1]))
        raise ApuError(
            "DIVERGED at song group {} (driver group {}), write {}: "
            "{} after {} compared writes".format(
                result["group"], result["driver_tick"], pair_index, detail,
                result["writes"]))
    if verbose:
        print("  markers GB {}, WSC {} (GB groups {}, WSC groups {})".format(
            result["gb_markers"], result["wsc_markers"],
            result["gb_groups"], result["wsc_groups"]))
    print("  {}: {} song ticks, {} writes compared "
          "(last driver groups GB {}, WSC {})".format(
              config["name"], result["groups"], result["writes"],
              result["gb_start_group"], result["wsc_start_group"]))
    if config.get("expectStop"):
        last = result["last_gb"]
        cut = any(reg in (0x02, 0x07, 0x0C, 0x11) and value == 0
                  for reg, value in last)
        if not cut:
            raise ApuError("expected a music-stop cut in the last group: {}"
                           .format(last))
        print("  stop cut: {}".format(
            ", ".join("{}={:02X}".format(reg_name(r), v) for r, v in last)))
    return result


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--config", action="append", default=[])
    parser.add_argument("--all", action="store_true",
                        help="run every config in wsc/oracle/apu/")
    parser.add_argument("--verbose", action="store_true")
    parser.add_argument("-j", "--jobs", type=int, default=os.cpu_count() or 1,
                        help="configs to run concurrently (1 is serial)")
    args = parser.parse_args(argv)

    configs = [Path(path) for path in args.config]
    if args.all:
        configs.extend(sorted((gbdiff.ORACLE_DIR / "apu").glob("*.json")))
    if not configs:
        parser.error("give --config FILE or --all")
    configs = [
        path if path.is_absolute() else (gbdiff.ROOT / path).resolve()
        for path in configs
    ]

    jobs = max(1, args.jobs)
    try:
        if jobs == 1 or len(configs) == 1:
            for path in configs:
                print("== {}".format(path.name))
                run_config(path, args.verbose)
            return 0

        # Build the shared gamerom, cores and variant exports once before the
        # configs run in parallel; each config has its own work directory.
        loaded = []
        for path in configs:
            try:
                loaded.append(json.loads(path.read_text()))
            except (OSError, json.JSONDecodeError) as exc:
                raise ApuError("cannot read config {}: {}".format(
                    path, exc)) from exc
        gbdiff.prepare_shared(loaded)
        gbdiff._build_allowed = False

        def one(path):
            print("== {}".format(path.name))
            run_config(path, args.verbose)

        errors = []
        with concurrent.futures.ThreadPoolExecutor(
                max_workers=min(jobs, len(configs))) as pool:
            futures = [pool.submit(one, path) for path in configs]
            for path, future in zip(configs, futures):
                try:
                    future.result()
                except (ApuError, gbdiff.OracleError) as exc:
                    errors.append((path, exc))
        for path, exc in errors:
            print("apu_oracle: {}: {}".format(path.name, exc),
                  file=sys.stderr)
        return 1 if errors else 0
    except (ApuError, gbdiff.OracleError, OSError) as exc:
        print("apu_oracle: {}".format(exc), file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
