#!/usr/bin/env python3
"""Run the real-project compatibility survey for GB-compatible WSC builds.

The project list is a tab-separated file (default
``wsc/tools/compat_projects.txt``)::

    id <TAB> project.gbsproj <TAB> source URL <TAB> commit <TAB> licence <TAB> note

Project paths are relative to the repository root.  For every project this
script builds with ``make:wsc --screen-mode gb``, boots the resulting ROM in
wsrun with a fixed input script, samples frames, and writes a summary table.
Build and boot artefacts live under ``wsc/build/compat/`` (gitignored).

By default an existing ROM is reused; pass ``--force-build`` to rebuild it.
Boots are always re-run from the ROM, so the table can be regenerated without
recompiling every project.
"""

import argparse
import concurrent.futures
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import wave
from pathlib import Path

HERE = Path(__file__).resolve().parent
WSC_DIR = HERE.parent
ROOT = WSC_DIR.parent
WORK = WSC_DIR / "build" / "compat"
CLI = ROOT / "out" / "cli" / "gb-studio-cli.js"
WSRUN = WSC_DIR / "build" / "wsrun"
CORE = WSC_DIR / "build" / "mednafen_wswan_libretro.so"
NM = Path("/opt/wonderful/toolchain/gcc-ia16-elf/bin/ia16-elf-nm")
WF_ENV = Path("/opt/wonderful/bin/wf-env")
DEFAULT_PROJECTS = HERE / "compat_projects.txt"
SAMPLE_FRAMES = (60, 300, 700, 1200, 1500)
BOOT_FRAMES = 1500

INPUT_SCRIPT = """\
90 START
96 -
150 A
154 -
230 A
234 -
300 START
310 -
380 X3
388 -
450 A
456 -
600 A
606 -
700 START
710 -
800 X2
880 -
950 A
956 -
1100 A
1106 -
1200 START
1210 -
"""

SCENE_TYPES = {
    "0": "TOPDOWN",
    "1": "PLATFORM",
    "2": "ADVENTURE",
    "3": "SHMUP",
    "4": "POINTNCLICK",
}

BUILD_PATTERNS = (
    ("__mute_mask_", "legacy sound-effect mask symbols missing (WSC stubs)"),
    ("missing or no background assigned", "source project is missing a background asset"),
    ("Invalid PNG", "project assets are Git LFS pointers (not fetched)"),
    ("No scenes are included", "empty project (no scenes)"),
    ("reading 'symbol'", "1.x migration: event actor reference not resolved"),
    ("plugins/", "legacy plugin event script incompatible with current JS API"),
    ("could not find symbol", "missing generated symbol (WSC converter)"),
    ("IRAM may be full", "IRAM overflow"),
    ("overflow", "ROM/RAM allocation overflow"),
    ("unsupported directive", "unsupported exported script directive"),
)


def repo_env():
    env = dict(os.environ)
    env["WONDERFUL_TOOLCHAIN"] = "/opt/wonderful"
    bin_dir = "/opt/wonderful/bin"
    env["PATH"] = bin_dir + os.pathsep + env.get("PATH", "")
    env.setdefault("LC_ALL", "C")
    return env


def run_logged(command, log_path, env, timeout):
    """Run a command with stdout/stderr in one file. Return (code, text)."""
    log_path = Path(log_path)
    log_path.parent.mkdir(parents=True, exist_ok=True)
    try:
        with open(log_path, "w", encoding="utf-8") as log:
            proc = subprocess.run(
                command,
                cwd=str(ROOT),
                env=env,
                stdout=log,
                stderr=subprocess.STDOUT,
                text=True,
                timeout=timeout,
            )
        code = proc.returncode
    except subprocess.TimeoutExpired:
        code = 124
        with open(log_path, "a", encoding="utf-8") as log:
            log.write("\ncompat_survey: timeout after {}s\n".format(timeout))
    except OSError as exc:
        code = 127
        with open(log_path, "a", encoding="utf-8") as log:
            log.write("\ncompat_survey: cannot run {}: {}\n".format(command[0], exc))
    try:
        text = log_path.read_text(errors="replace")
    except OSError:
        text = ""
    return code, text


def ensure_tools():
    if not CLI.is_file():
        # Same install/build path as build_product.sh.
        helper = WSC_DIR / "tools" / "ensure-cli.sh"
        subprocess.run(
            ["bash", "-c", 'source "$1"; ensure_cli "$2" "$3"',
             "_", str(helper), str(ROOT), str(CLI)],
            cwd=str(ROOT), check=True)
    if not WSRUN.is_file() or not CORE.is_file():
        subprocess.run(
            ["make", "-C", str(WSC_DIR), "wsrun"],
            cwd=str(ROOT), check=True, env=repo_env())


def read_manifest(path):
    projects = []
    for lineno, raw in enumerate(Path(path).read_text().splitlines(), 1):
        if not raw.strip() or raw.lstrip().startswith("#"):
            continue
        fields = raw.split("\t")
        if len(fields) < 5:
            raise SystemExit(
                "{}:{}: expected id, path, URL, commit, licence".format(
                    path, lineno))
        fields += [""] * (6 - len(fields))
        projects.append({
            "id": fields[0].strip(),
            "path": fields[1].strip(),
            "url": fields[2].strip(),
            "commit": fields[3].strip(),
            "license": fields[4].strip(),
            "note": fields[5].strip(),
        })
    return projects


def project_path(entry):
    path = Path(entry["path"])
    return path if path.is_absolute() else ROOT / path


def load_metadata(entry):
    path = project_path(entry)
    meta = {
        "name": entry["id"],
        "version": "?",
        "release": "",
        "scene_types": [],
        "plugins": 0,
        "engine_eject": False,
        "screen_mode": "",
    }
    if not path.is_file():
        return meta
    try:
        data = json.loads(path.read_text())
    except (OSError, ValueError):
        return meta
    name = data.get("name") or entry["id"]
    if "___" in name or name == "project_name":
        name = entry["id"]
    meta["name"] = name
    meta["version"] = str(data.get("_version") or "?")
    meta["release"] = str(data.get("_release") or "")
    root = path.parent

    inline_scenes = data.get("scenes")
    types = []
    if isinstance(inline_scenes, list):
        for scene in inline_scenes:
            value = scene.get("type")
            if value is None:
                types.append("TOPDOWN")
            else:
                types.append(SCENE_TYPES.get(str(value), str(value)))
    else:
        for scene_path in sorted(root.rglob("scene.gbsres")):
            try:
                scene = json.loads(scene_path.read_text())
            except (OSError, ValueError):
                continue
            value = scene.get("type")
            if value:
                types.append(SCENE_TYPES.get(str(value), str(value)))
    if not types:
        types = ["TOPDOWN"]
    seen = []
    for value in types:
        if value not in seen:
            seen.append(value)
    meta["scene_types"] = seen

    plugin_root = root / "plugins"
    if plugin_root.is_dir():
        meta["plugins"] = sum(
            1 for p in plugin_root.rglob("*.js")
            if p.is_file() and p.name.lower() != "readme.js")
    meta["engine_eject"] = (
        (root / "assets" / "engine" / "engine.json").is_file()
        or (root / "project" / "engine.json").is_file())

    settings = data.get("settings")
    if isinstance(settings, dict):
        meta["screen_mode"] = str(settings.get("screenMode") or "")
    return meta


def build_project(entry, force):
    project = project_path(entry)
    out = WORK / "out" / entry["id"]
    rom = out / "game.wsc"
    log = out / "build.log"
    state = out / "state"
    tmp = out / "tmp"
    result = {
        "ok": False,
        "rom": str(rom),
        "size": 0,
        "class": "",
        "error": "",
    }
    if force:
        for path in (state, tmp, rom):
            if path.is_dir():
                shutil.rmtree(path, ignore_errors=True)
            elif path.exists():
                path.unlink()
    if not project.is_file():
        result["class"] = "project file missing (not collected)"
        result["error"] = str(project)
        return result
    if rom.is_file() and not force:
        result.update(ok=True, size=rom.stat().st_size)
        return result

    out.mkdir(parents=True, exist_ok=True)
    env = repo_env()
    env.update({
        "TMPDIR": str(tmp),
        "WSC_PRODUCT_STATE": str(state),
        "ELECTRON_OVERRIDE_DIST_PATH": str(ROOT / "node_modules" / "electron" / "dist"),
        "ELECTRON_SKIP_BINARY_DOWNLOAD": "1",
    })
    command = [
        "node", str(CLI), "--screen-mode", "gb", "make:wsc",
        str(project), str(rom),
    ]
    code, text = run_logged(command, log, env, 900)
    if code == 0 and rom.is_file():
        result.update(ok=True, size=rom.stat().st_size)
        return result

    result["class"], result["error"] = classify_build_failure(text)
    return result


def classify_build_failure(text):
    lines = [line.strip() for line in text.splitlines() if line.strip()]
    errors = [line for line in lines if line.startswith("error:")]
    error = errors[-1] if errors else (lines[-1] if lines else "build failed")
    for needle, label in BUILD_PATTERNS:
        if needle in text:
            return label, error
    return "compiler error", error


def parse_watch(path):
    """Return (initial, [(frame, value), ...]) from a GBWATCH file."""
    try:
        data = Path(path).read_bytes()
    except OSError:
        return 0, []
    if len(data) < 24 or data[:8] != b"GBWATCH\0":
        return 0, []
    width, initial, count = struct.unpack("<III", data[12:24])
    values = []
    for index in range(count):
        offset = 24 + index * 8
        if offset + 8 > len(data):
            break
        frame, value = struct.unpack("<II", data[offset:offset + 8])
        values.append((frame, value))
    return initial, values


def elf_symbols(elf):
    symbols = {}
    try:
        text = subprocess.check_output([str(NM), str(elf)], text=True,
                                       stderr=subprocess.DEVNULL)
    except (OSError, subprocess.CalledProcessError):
        return symbols
    for line in text.splitlines():
        parts = line.split()
        if len(parts) != 3 or parts[1] not in "bBdD":
            continue
        name = parts[2]
        if name.startswith(".bss."):
            name = name[5:]
        name = name.rstrip("!&")
        if name not in symbols:
            symbols[name] = int(parts[0], 16)
    return symbols


def frame_stats(raw_path):
    width, height = 224, 144
    try:
        data = Path(raw_path).read_bytes()
    except OSError:
        return {"colors": 0, "center_colors": 0, "border_ok": False,
                "pixels": b"", "missing": True}
    if len(data) != width * height * 3:
        return {"colors": 0, "center_colors": 0, "border_ok": False,
                "pixels": data, "missing": False}
    border = set()
    center = set()
    for y in range(height):
        row = y * width * 3
        for x in range(width):
            pixel = data[row + x * 3:row + x * 3 + 3]
            if x < 32 or x >= 192:
                border.add(pixel)
            else:
                center.add(pixel)
    return {
        "colors": len(border | center),
        "center_colors": len(center),
        "border_ok": len(border) == 1,
        "pixels": data,
        "missing": False,
    }


def audio_stats(wav_path):
    try:
        with wave.open(str(wav_path)) as handle:
            frames = handle.getnframes()
            width = handle.getsampwidth()
            data = handle.readframes(frames)
    except (OSError, wave.Error):
        return {"peak": 0, "nonzero": 0.0}
    if width != 2 or not data:
        return {"peak": 0, "nonzero": 0.0}
    values = struct.unpack("<{}h".format(len(data) // 2), data)
    peak = max((abs(value) for value in values), default=0)
    nonzero = sum(1 for value in values if value != 0) / len(values)
    return {"peak": peak, "nonzero": round(nonzero, 3)}


def run_sample(entry, rom, frame, env, out_dir):
    raw = out_dir / "f{}.rgb".format(frame)
    png = out_dir / "f{}.png".format(frame)
    log = out_dir / "run{}.log".format(frame)
    command = [
        str(WSRUN), "--core", str(CORE), "--rom", str(rom),
        "--frames", str(frame), "--input", str(out_dir / "input.txt"),
        "--raw", str(raw), "--png", str(png),
    ]
    code, _ = run_logged(command, log, env, 30)
    return frame, code, frame_stats(raw)


def boot_project(entry, build, env):
    out_dir = WORK / "out" / entry["id"] / "boot"
    result = {
        "booted": False,
        "gameplay": False,
        "border_ok": True,
        "frames": {},
        "ticks": 0,
        "exception": 0,
        "exception_events": [],
        "scene_changes": 0,
        "audio": {"peak": 0, "nonzero": 0.0},
        "failure": "",
        "wsrun_error": "",
    }
    rom = Path(build["rom"])
    if not build["ok"] or not rom.is_file():
        return result
    elf = WORK / "out" / entry["id"] / "state" / "build" / "product.elf"
    symbols = elf_symbols(elf)
    game_time = symbols.get("game_time")
    exception = symbols.get("vm_exception_code")
    if game_time is None or exception is None:
        result["failure"] = "boot symbols missing (game_time/vm_exception_code)"
        return result

    out_dir.mkdir(parents=True, exist_ok=True)
    (out_dir / "input.txt").write_text(INPUT_SCRIPT)

    previous_pixels = None
    for frame in SAMPLE_FRAMES:
        frame_no, code, stats = run_sample(entry, rom, frame, env, out_dir)
        changed = 0.0
        if previous_pixels is not None and stats["pixels"]:
            if len(previous_pixels) == len(stats["pixels"]):
                changed_pixels = sum(
                    1 for offset in range(0, len(stats["pixels"]), 3)
                    if stats["pixels"][offset:offset + 3]
                    != previous_pixels[offset:offset + 3])
                changed = changed_pixels / (224 * 144)
        if stats["pixels"]:
            previous_pixels = stats["pixels"]
        result["frames"][str(frame_no)] = {
            "exit": code,
            "colors": stats["colors"],
            "center_colors": stats["center_colors"],
            "border_ok": stats["border_ok"],
            "changed": round(changed, 4),
        }
        if code != 0:
            result["wsrun_error"] = (
                "hang: wsrun timeout at frame {}".format(frame)
                if code == 124 else "wsrun exit {} at frame {}".format(code, frame))
        if not stats.get("missing") and not stats["border_ok"]:
            result["border_ok"] = False

    def capture(frames, stem):
        exc_path = out_dir / (stem + ".exceptions.bin")
        ram_path = out_dir / (stem + ".ram")
        wav_path = out_dir / (stem + ".wav")
        audio_log = out_dir / (stem + ".audio.log")
        final_log = out_dir / (stem + ".log")
        command = [
            str(WSRUN), "--core", str(CORE), "--rom", str(rom),
            "--frames", str(frames), "--input", str(out_dir / "input.txt"),
            "--ram", str(ram_path),
            "--tick", "0x{:x}:1".format(game_time),
            "--watch", "0x{:x}:1".format(exception),
            "--watch-out", str(exc_path),
            "--audio-out", str(wav_path), "--audio-log", str(audio_log),
        ]
        code, text = run_logged(command, final_log, env, 90)
        match = re.search(r"ticks=(\d+)", text)
        initial, events = parse_watch(exc_path)
        exception_code = initial
        try:
            ram = ram_path.read_bytes()
            exception_code = ram[exception]
        except (OSError, IndexError):
            pass
        return {
            "code": code,
            "frames": frames,
            "ticks": int(match.group(1)) if match else 0,
            "exception": exception_code,
            "events": events,
            "audio": audio_stats(wav_path),
        }

    captured = capture(BOOT_FRAMES, "final")
    if captured["code"] == 124:
        # The game hangs before the full run: keep the hang as the failure but
        # measure audio, ticks and exception state from a run that completes.
        early = capture(900, "early")
        if early["code"] == 0:
            early["code"] = 124
            captured = early
    result["ticks"] = captured["ticks"]
    result["exception_events"] = captured["events"]
    result["scene_changes"] = sum(1 for _, value in captured["events"] if value == 2)
    result["exception"] = captured["exception"]
    result["audio"] = captured["audio"]
    if captured["code"] != 0:
        result["wsrun_error"] = (
            "hang: wsrun timeout" if captured["code"] == 124
            else "wsrun final exit {}".format(captured["code"]))

    # A frame with one centre colour is a blank display; the initial logo
    # frames may legitimately be blank, so require a later visible frame.
    visible = [
        int(frame) for frame, info in result["frames"].items()
        if info["center_colors"] > 1
    ]
    result["booted"] = bool(visible)
    late_motion = any(
        info.get("changed", 0.0) >= 0.005
        for frame, info in result["frames"].items() if int(frame) >= 300)
    result["gameplay"] = (
        result["booted"]
        and (result["scene_changes"] >= 2 or late_motion))

    fatal_exception = result["exception"] not in (0, 1, 2, 3, 4, 5)
    if fatal_exception:
        first = next(
            (frame for frame, value in result["exception_events"]
             if value == result["exception"]),
            None)
        result["failure"] = "VM exception {} at frame {}".format(
            result["exception"], first if first is not None else "?")
    elif result["booted"]:
        blank_after = None
        previous_visible = False
        for frame in SAMPLE_FRAMES:
            info = result["frames"].get(str(frame))
            if not info:
                continue
            if info["center_colors"] > 1:
                previous_visible = True
            elif previous_visible and blank_after is None:
                blank_after = frame
        if blank_after is not None:
            result["failure"] = "blank screen from frame {}".format(blank_after)
        elif result["scene_changes"] <= 1 and not late_motion:
            result["failure"] = "static screen (no scene change or motion)"
        elif not result["gameplay"]:
            result["failure"] = "no visible gameplay progress"
    if result["wsrun_error"]:
        if result["failure"]:
            result["failure"] += "; " + result["wsrun_error"]
        else:
            result["failure"] = result["wsrun_error"]
    return result


def analyse(entry, build, boot):
    meta = load_metadata(entry)
    return {
        "id": entry["id"],
        "name": meta["name"],
        "version": meta["version"],
        "release": meta["release"],
        "scene_types": meta["scene_types"],
        "plugins": meta["plugins"],
        "engine_eject": meta["engine_eject"],
        "url": entry["url"],
        "commit": entry["commit"],
        "license": entry["license"],
        "note": entry["note"],
        "build": build,
        "boot": boot,
    }


def render_table(rows):
    lines = [
        "| Project | GB Studio | Scene types | Builds | Boots | Gameplay | Audio | First failure |",
        "| --- | --- | --- | --- | --- | --- | --- | --- |",
    ]
    for row in rows:
        build = row["build"]
        boot = row["boot"]
        scene_types = ", ".join(row["scene_types"]) or "?"
        builds = "yes ({}K)".format(build["size"] // 1024) if build["ok"] else "no"
        boots = "yes" if boot["booted"] else ("no" if build["ok"] else "n/a")
        gameplay = "yes" if boot["gameplay"] else ("no" if build["ok"] else "n/a")
        audio = "yes" if boot["audio"]["peak"] > 0 else ("no" if build["ok"] else "n/a")
        failure = boot["failure"] or build["class"] or "none observed"
        if not build["ok"]:
            failure = build["class"] or failure
        lines.append("| {} | {} | {} | {} | {} | {} | {} | {} |".format(
            row["name"].replace("|", "\\|"),
            row["version"],
            scene_types.replace("|", "\\|"),
            builds, boots, gameplay, audio,
            failure.replace("|", "\\|"),
        ))
    return "\n".join(lines)


def render_provenance(rows):
    lines = [
        "| Project | Source | Commit | Licence | Notes |",
        "| --- | --- | --- | --- | --- |",
    ]
    for row in rows:
        lines.append("| {} | {} | `{}` | {} | {} |".format(
            row["name"].replace("|", "\\|"),
            row["url"],
            row["commit"][:12],
            row["license"],
            row["note"].replace("|", "\\|"),
        ))
    return "\n".join(lines)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--projects", default=str(DEFAULT_PROJECTS),
                        help="tab-separated project list")
    parser.add_argument("--force-build", action="store_true",
                        help="rebuild even if the ROM exists")
    parser.add_argument("--no-boot", action="store_true",
                        help="build only")
    parser.add_argument("--only", nargs="+", metavar="ID",
                        help="survey only these project ids")
    parser.add_argument("--jobs", type=int, default=min(4, os.cpu_count() or 1))
    parser.add_argument("--json-out", default=str(WORK / "survey.json"))
    parser.add_argument("--markdown-out", default=str(WORK / "survey.md"))
    args = parser.parse_args()

    ensure_tools()
    entries = read_manifest(args.projects)
    if args.only:
        wanted = set(args.only)
        entries = [entry for entry in entries if entry["id"] in wanted]
        missing = wanted - {entry["id"] for entry in entries}
        if missing:
            raise SystemExit("unknown project id(s): {}".format(
                ", ".join(sorted(missing))))
    env = repo_env()

    builds = {}
    if args.jobs > 1:
        with concurrent.futures.ThreadPoolExecutor(max_workers=args.jobs) as pool:
            futures = {
                pool.submit(build_project, entry, args.force_build): entry
                for entry in entries
            }
            for future in concurrent.futures.as_completed(futures):
                entry = futures[future]
                builds[entry["id"]] = future.result()
                print("build {}: {}".format(
                    entry["id"],
                    "ok" if builds[entry["id"]]["ok"]
                    else builds[entry["id"]]["class"]), flush=True)
    else:
        for entry in entries:
            builds[entry["id"]] = build_project(entry, args.force_build)
            print("build {}: {}".format(
                entry["id"],
                "ok" if builds[entry["id"]]["ok"]
                else builds[entry["id"]]["class"]), flush=True)

    boots = {}
    if not args.no_boot:
        if args.jobs > 1:
            with concurrent.futures.ThreadPoolExecutor(max_workers=args.jobs) as pool:
                futures = {
                    pool.submit(boot_project, entry, builds[entry["id"]], env): entry
                    for entry in entries if builds[entry["id"]]["ok"]
                }
                for future in concurrent.futures.as_completed(futures):
                    entry = futures[future]
                    boots[entry["id"]] = future.result()
                    print("boot  {}: {}".format(entry["id"],
                                                boots[entry["id"]]["failure"] or "ok"),
                          flush=True)
        else:
            for entry in entries:
                if not builds[entry["id"]]["ok"]:
                    continue
                boots[entry["id"]] = boot_project(entry, builds[entry["id"]], env)
                print("boot  {}: {}".format(entry["id"],
                                            boots[entry["id"]]["failure"] or "ok"),
                      flush=True)

    empty_boot = {
        "booted": False, "gameplay": False, "border_ok": True, "frames": {},
        "ticks": 0, "exception": 0, "exception_events": [], "scene_changes": 0,
        "audio": {"peak": 0, "nonzero": 0.0}, "failure": "", "wsrun_error": "",
    }
    rows = [analyse(entry, builds[entry["id"]], boots.get(entry["id"], empty_boot))
            for entry in entries]

    table = render_table(rows)
    provenance = render_provenance(rows)
    json_path = Path(args.json_out)
    markdown_path = Path(args.markdown_out)
    json_path.parent.mkdir(parents=True, exist_ok=True)
    json_path.write_text(json.dumps(rows, indent=2) + "\n")
    markdown_path.write_text(
        "# Compatibility survey\n\n" + table + "\n\n## Provenance\n\n" +
        provenance + "\n")

    print()
    print(table)
    print()
    print(provenance)
    print()
    print("wrote {} and {}".format(json_path, markdown_path))
    failed = [row["id"] for row in rows
              if not row["build"]["ok"] or row["boot"]["failure"]]
    print("{} project(s) with a build or boot failure".format(len(failed)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
