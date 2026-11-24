#!/usr/bin/env python3
"""Differential GB-vs-WSC engine oracle.

Builds a project ROM with the pinned, pre-WSC GB Studio engine, runs it in a
Game Boy libretro core next to the WSC gamerom, and compares engine RAM by the
engine's own ``game_time`` tick rather than by emulator frame.

The intended differences (screen width, off-screen actor activation and the
scene's random-driven actor) live in wsc/oracle/*.json. A config may select a
project variant from wsc/oracle/variants/: a small list of JSON edits applied
to both the temporary GB project and a separate WSC export/gamerom build.
Every RAM address is resolved from the build's own symbols and every struct
offset is compiled by the toolchain that built that side, with a tiny offsetof
probe.
"""

import argparse
import concurrent.futures
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tarfile
import time
import urllib.request
from pathlib import Path

HERE = Path(__file__).resolve().parent
WSC_DIR = HERE.parent
ROOT = WSC_DIR.parent
BUILD = WSC_DIR / "build"
ORACLE_DIR = WSC_DIR / "oracle"
VARIANTS_DIR = ORACLE_DIR / "variants"

# Last GBVM revision before the WSC work began (C03 changed vm.c/vm.h), from
# the vendored appData/engine/gbvm history. This is GB Studio 4.3.2's engine.
GB_ENGINE_REV = "b242ab79fd8a6aa0fe41d43b51a345685b11f9c3"

# Same GBDK-2020 release as wsc/tools/s2c_check.py (GB Studio 4.3.2's build
# tools hash in buildTools/dependencies.lock matches this archive).
GBDK_URL = (
    "https://github.com/gbdk-2020/gbdk-2020/releases/download/"
    "4.5.0/gbdk-linux64.tar.gz"
)
GBDK_SHA256 = "d7857a5f6d135ee4c249043ca26aad9f2ec8ab5d4106d97720d404114f42605c"

GB_CORE_NAME = "sameboy_libretro.so"
WSC_CORE_NAME = "mednafen_wswan_libretro.so"
WSRUN = BUILD / "wsrun"
GB_CORE = BUILD / GB_CORE_NAME
WSC_CORE = BUILD / WSC_CORE_NAME
WSC_ROM = WSC_DIR / "gamerom" / "gamerom.wsc"
WSC_ELF = WSC_DIR / "gamerom" / "build" / "gamerom.elf"

# The GB side must be built by the compiler and engine from the same pinned
# revision. The current compiler will start emitting screen-independent
# values (C33), so pairing it with the pinned engine would compile one data
# model with another engine's expectations.
GB_CLI_ROOT = BUILD / "gb-cli" / GB_ENGINE_REV
GB_CLI_REPO = GB_CLI_ROOT / "repo"
GB_CLI = GB_CLI_REPO / "out" / "cli" / "gb-studio-cli.js"

# Inputs whose changes make a cached export stale.
COMPILER_DIGEST_ROOTS = (
    ROOT / "src" / "lib" / "compiler",
    ROOT / "src" / "lib" / "events",
    ROOT / "src" / "shared" / "lib" / "resources",
    ROOT / "src" / "shared" / "lib" / "helpers",
)
COMPILER_DIGEST_FILES = (ROOT / "src" / "consts.ts",)

ACTIVE_FLAG = 0x20

# Filled by the build helpers so a run can report where its wall time went.
# gbdiff --all runs one config per process, so a module-level slot is enough.
_last_build_timings = {}

# --prepared config workers must not repeat the shared builds the driver did.
_build_allowed = True

# Platform-state symbols compared alongside the player actor fields. Sizes are
# the engine's own types; enums are read as one byte on both sides.
STATE_FIELDS = {
    "camera_x": 2,
    "camera_y": 2,
    "scroll_x": 2,
    "scroll_y": 2,
    "image_width": 2,
    "image_height": 2,
    "plat_vel_x": 2,
    "plat_vel_y": 2,
    "plat_delta_x": 2,
    "plat_delta_y": 2,
    "plat_state": 1,
    "plat_next_state": 1,
    "plat_jump_type": 1,
    "plat_run_stage": 1,
    "plat_grounded": 1,
    "plat_on_slope": 1,
    "plat_slope_y": 1,
    "plat_hold_jump_timer": 1,
    "plat_coyote_timer": 1,
    "plat_jump_buffer_timer": 1,
    "plat_extra_jumps_counter": 1,
    "plat_wall_jump_counter": 1,
    "plat_wall_col": 1,
    "plat_drop_timer": 1,
    "plat_ladder_block_h": 1,
    "plat_ladder_block_v": 1,
    "plat_is_actor_attached": 1,
    "plat_dash_pressed": 1,
    "plat_dash_cooldown_timer": 1,
    "plat_dash_currentframe": 1,
    "plat_tap_timer": 1,
    "plat_anim_dirty": 1,
    "shooter_scroll_speed": 1,
    "shooter_reached_end": 1,
    "shooter_dest": 2,
    "shooter_direction": 1,
    "last_hit_trigger": 1,
    "player_iframes": 1,
    # Adventure state engine fields and runtime state.
    "adv_walk_vel": 2,
    "adv_run_vel": 2,
    "adv_dec": 2,
    "adv_turn_acc": 2,
    "adv_walk_acc": 2,
    "adv_run_acc": 2,
    "adv_knockback_vel_x": 2,
    "adv_knockback_vel_y": 2,
    "adv_knockback_frames": 1,
    "adv_dash_active": 1,
    "adv_dash_mask": 1,
    "adv_dash_dist": 2,
    "adv_dash_frames": 1,
    "adv_dash_ready_frames": 1,
    "adv_dash_deadzone": 1,
    "adv_push_delay_frames": 1,
    "adv_state": 1,
    "adv_next_state": 1,
    "adv_vel_x": 2,
    "adv_vel_y": 2,
    "adv_knockback_timer": 1,
    "adv_anim_dirty": 1,
    "adv_is_actor_attached": 1,
    "adv_attached_prev_x": 2,
    "adv_attached_prev_y": 2,
    "adv_temp_y": 2,
    "adv_dash_cooldown_timer": 1,
    "adv_dash_per_frame": 2,
    "adv_dash_currentframe": 1,
    "adv_tap_timer": 1,
    "adv_dash_dir": 1,
    "adv_camera_deadzone_x": 1,
    "adv_camera_deadzone_y": 1,
    "adv_camera_transitioning": 1,
    "adv_push_timer": 1,
    # Overlay/text renderer state (wsc/tools/gbdiff.py compare.textBytes and
    # compare.vwfBytes read the text buffer and the in-flight VWF tile).
    "win_pos_x": 1,
    "win_pos_y": 1,
    "win_dest_pos_x": 1,
    "win_dest_pos_y": 1,
    "text_drawn": 1,
    "text_draw_speed": 1,
    "current_text_speed": 1,
    "text_ff": 1,
    "text_bkg_fill": 1,
    "vwf_current_mask": 1,
    "vwf_current_rotate": 1,
    "vwf_direction": 1,
    "vwf_current_font_idx": 1,
}

CAMERA_FIELDS = ("camera_x", "camera_y", "scroll_x", "scroll_y")

# Overlay/text fields.  With compare.uiWhenSettled these are compared only on
# ticks where both sides are settled (window at its destination, text drawn)
# and the state is stable through the next sample.  The WSC HAL returns from
# wait_vblank on the first line after the libretro frame boundary (C12a), so
# work done after a modal wait (loading/laying out the next box) is sampled
# one frame later on WSC than on the GB; the settled rule compares the layout
# result instead of that trace phase.
UI_STATE_FIELDS = frozenset({
    "win_pos_x", "win_pos_y", "win_dest_pos_x", "win_dest_pos_y",
    "text_drawn", "text_draw_speed", "current_text_speed", "text_ff",
    "text_bkg_fill", "vwf_current_mask", "vwf_current_rotate",
    "vwf_direction", "vwf_current_font_idx",
})

# parallax_row_t is six bytes on both toolchains (all members are 8-bit).
PARALLAX_ROW_SIZE = 6
PARALLAX_FIELD_OFFSETS = {
    "scx": 0,
    "next_y": 1,
    "shift": 2,
    "start_tile": 3,
    "tile_height": 4,
    "shadow_scx": 5,
}

FIELD_NAMES = ("flags", "pos", "x", "y", "dir", "frame", "animation",
               "move_speed", "collision_group", "size", "count")

# Projectile probe fields. The active list is walked from
# projectiles_active_head; pos/delta_pos add their member offsets to the
# struct base like the actor probe does.
PROJECTILE_FIELD_NAMES = ("pos", "x", "y", "delta_pos", "delta_x",
                          "delta_y", "frame", "def", "next", "size",
                          "life_time", "max")


class OracleError(Exception):
    pass


def run(argv, cwd=None, env=None, what=None):
    what = what or " ".join(str(a) for a in argv)
    try:
        proc = subprocess.run(
            [str(a) for a in argv],
            cwd=str(cwd) if cwd else None,
            env=env,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
        )
    except OSError as exc:
        raise OracleError("cannot run {}: {}".format(what, exc)) from exc
    if proc.returncode != 0:
        tail = "\n".join(proc.stdout.strip().splitlines()[-12:])
        raise OracleError("{} failed (exit {}):\n{}".format(
            what, proc.returncode, tail))
    return proc.stdout


def ensure_dir(path):
    path.mkdir(parents=True, exist_ok=True)
    return path


def ensure_gbdk():
    dest = BUILD / "gbdk"
    root = dest / "gbdk"
    if (root / "bin" / "lcc").is_file() and (root / "bin" / "sdcc").is_file():
        return root
    if not _build_allowed:
        raise OracleError("GBDK is not extracted at {} (prepared run)".format(
            root))
    dest.mkdir(parents=True, exist_ok=True)
    archive = dest / "gbdk-linux64.tar.gz"
    if not archive.is_file():
        print("gbdiff: downloading GBDK 4.5.0", file=sys.stderr)
        tmp = archive.with_suffix(".tmp")
        with urllib.request.urlopen(GBDK_URL) as response, open(tmp, "wb") as out:
            shutil.copyfileobj(response, out)
        os.replace(tmp, archive)
    digest = hashlib.sha256(archive.read_bytes()).hexdigest()
    if digest != GBDK_SHA256:
        raise OracleError(
            "GBDK archive hash mismatch: got {}, want {}".format(
                digest, GBDK_SHA256))
    with tarfile.open(archive, "r:gz") as tar:
        tar.extractall(dest)
    if not (root / "bin" / "lcc").is_file():
        raise OracleError("GBDK does not contain bin/lcc after extraction")
    return root


def ensure_pinned_cli():
    """Build (once) the CLI from the same revision as the pinned GB engine.

    The extracted tree is cached under wsc/build/gb-cli/<revision>/. Its
    node_modules is a symlink to the checkout's, so the webpack build does
    not download anything.
    """
    if GB_CLI.is_file():
        return GB_CLI
    if not _build_allowed:
        raise OracleError("pinned GB CLI is not built at {} (prepared run)"
                          .format(GB_CLI))
    print("gbdiff: building the pinned GB CLI from {}".format(
        GB_ENGINE_REV[:12]), file=sys.stderr)
    ensure_dir(GB_CLI_ROOT)
    if not (GB_CLI_REPO / "package.json").is_file():
        shutil.rmtree(GB_CLI_REPO, ignore_errors=True)
        ensure_dir(GB_CLI_REPO)
        try:
            archive = subprocess.check_output(
                ["git", "archive", GB_ENGINE_REV], cwd=str(ROOT))
        except (OSError, subprocess.CalledProcessError) as exc:
            raise OracleError("cannot archive the pinned GB CLI tree: {}".format(
                exc)) from exc
        archive_file = GB_CLI_ROOT / "repo.tar"
        archive_file.write_bytes(archive)
        run(["tar", "-x", "-C", GB_CLI_REPO, "-f", archive_file],
            what="extract pinned GB CLI")
        archive_file.unlink()
    node_modules = GB_CLI_REPO / "node_modules"
    if not node_modules.exists():
        node_modules.symlink_to(ROOT / "node_modules")
    env = dict(os.environ)
    env.update({
        "NO_TYPE_CHECKING": "1",
        "SKIP_YARN_COREPACK_CHECK": "1",
        "ELECTRON_SKIP_BINARY_DOWNLOAD": "1",
    })
    run(["npm", "run", "make:cli"], cwd=GB_CLI_REPO, env=env,
        what="pinned GB CLI build")
    if not GB_CLI.is_file():
        raise OracleError("pinned GB CLI was not built at {}".format(GB_CLI))
    return GB_CLI


def compiler_digest():
    """Fingerprint the compiler/event sources used to produce an export."""
    digest = hashlib.sha256()
    paths = []
    for root in COMPILER_DIGEST_ROOTS:
        paths.extend(path for path in root.rglob("*") if path.is_file())
    paths.extend(path for path in COMPILER_DIGEST_FILES if path.is_file())
    for path in sorted(paths):
        digest.update(str(path.relative_to(ROOT)).encode("utf-8"))
        digest.update(path.read_bytes())
    return digest.hexdigest()


def engine_digest():
    """Fingerprint the engine tree copied into an export.

    Variant exports cache their generated C tree; a changed engine header
    (for example the WSC music manager) must invalidate that cache just like
    a compiler change does.
    """
    digest = hashlib.sha256()
    root = ROOT / "appData" / "engine" / "gbvm"
    for path in sorted(root.rglob("*")):
        if path.is_file():
            digest.update(str(path.relative_to(ROOT)).encode("utf-8"))
            digest.update(path.read_bytes())
    return digest.hexdigest()


def project_digest():
    """Fingerprint the template project used by every GB and WSC build.

    Exports and GB ROMs are cached; editing a scene, script, asset or the
    project file must invalidate them.  The engine and compiler digests do
    not cover this data.
    """
    digest = hashlib.sha256()
    root = ROOT / "appData" / "templates" / "gbs2"
    for path in sorted(root.rglob("*")):
        if path.is_file():
            digest.update(str(path.relative_to(root)).encode("utf-8"))
            digest.update(path.read_bytes())
    return digest.hexdigest()


def ensure_wsrun():
    if not WSRUN.is_file():
        if not _build_allowed:
            raise OracleError("wsrun is not built at {} (prepared run)".format(
                WSRUN))
        run(["make", "-C", WSC_DIR / "tools" / "wsrun"], what="wsrun build")
    if not WSRUN.is_file():
        raise OracleError("wsrun was not built at {}".format(WSRUN))
    return WSRUN


def ensure_gb_core():
    if not GB_CORE.is_file():
        if not _build_allowed:
            raise OracleError("GB core is not built at {} (prepared run)"
                              .format(GB_CORE))
        run(["bash", WSC_DIR / "tools" / "wsrun" / "fetch-gb-core.sh"],
            what="SameBoy core fetch/build")
    if not GB_CORE.is_file():
        raise OracleError("GB core was not built at {}".format(GB_CORE))
    # SameBoy looks for boot images in the system directory wsrun provides.
    boot = BUILD / "sameboy" / "BootROMs" / "prebuilt" / "cgb_boot.bin"
    if boot.is_file():
        ensure_dir(BUILD / "wsrun-system")
        shutil.copyfile(boot, BUILD / "wsrun-system" / "cgb_boot.bin")
    return GB_CORE


def ensure_wsc_rom():
    started = time.perf_counter()
    if _build_allowed:
        run(["make", "-C", WSC_DIR / "gamerom"], what="WSC gamerom build")
    for path in (WSC_ROM, WSC_ELF, WSC_CORE):
        if not path.is_file():
            raise OracleError("missing WSC artifact {}".format(path))
    _last_build_timings.update({"wsc_build": time.perf_counter() - started})
    return WSC_ROM, WSC_ELF


def load_variant(config):
    """Load a project variant selected by the config's "variant" field."""
    name = config.get("variant")
    if not name:
        return None
    if not re.fullmatch(r"[A-Za-z0-9_.-]+", name):
        raise OracleError("invalid variant name {!r}".format(name))
    path = VARIANTS_DIR / (name + ".json")
    try:
        edits = json.loads(path.read_text())
    except (OSError, json.JSONDecodeError) as exc:
        raise OracleError("cannot read variant {}: {}".format(path, exc)) from exc
    if not isinstance(edits, list):
        raise OracleError("variant {} must be a JSON list of edits".format(path))
    for edit in edits:
        if not isinstance(edit, dict) or "file" not in edit or "path" not in edit:
            raise OracleError(
                "variant {} edit needs file, path and value: {!r}".format(
                    path, edit))
    return {
        "name": name,
        "path": path,
        "edits": edits,
        "digest": hashlib.sha256(path.read_bytes()).hexdigest(),
    }


def variant_path_parts(path):
    if isinstance(path, list):
        parts = [str(part) for part in path]
    elif isinstance(path, str):
        parts = path.split(".") if path else []
    else:
        raise OracleError("variant path must be a string or list: {!r}".format(
            path))
    if not parts or any(part == "" for part in parts):
        raise OracleError("variant path is empty: {!r}".format(path))
    return parts


def variant_set(root, path, value):
    """Set a JSON path, appending to a list when the final segment is "-"."""
    parts = variant_path_parts(path)
    node = root
    for part in parts[:-1]:
        if isinstance(node, list):
            node = node[int(part)]
        elif isinstance(node, dict):
            node = node[part]
        else:
            raise OracleError("variant path {!r} walks into a scalar".format(
                path))
    last = parts[-1]
    if isinstance(node, list):
        if last == "-":
            node.append(value)
        else:
            node[int(last)] = value
    elif isinstance(node, dict):
        if last == "-":
            raise OracleError("variant path {!r} appends to an object".format(
                path))
        node[last] = value
    else:
        raise OracleError("variant path {!r} ends in a scalar".format(path))


def apply_variant(project_dir, variant):
    """Apply a variant's edits to a project data directory in place."""
    for edit in variant["edits"]:
        relative = Path(edit["file"])
        if relative.is_absolute() or ".." in relative.parts:
            raise OracleError(
                "variant {} file {} leaves the project".format(
                    variant["path"], edit["file"]))
        target = project_dir / relative
        try:
            data = json.loads(target.read_text())
        except (OSError, json.JSONDecodeError) as exc:
            raise OracleError("cannot edit variant file {}: {}".format(
                target, exc)) from exc
        variant_set(data, edit["path"], edit.get("value"))
        target.write_text(json.dumps(data, indent=2) + "\n")


def cli_tmp_dir(config):
    """Short, stable CLI temp/cache root (see prepare_gb_project)."""
    digest = hashlib.sha1(config.get("name", "").encode("utf-8")).hexdigest()[:12]
    return ensure_dir(BUILD / "gb-tmp" / digest)


def prepare_gb_project(config, workdir, variant=None):
    config_text = json.dumps(config, sort_keys=True)
    variant_text = variant["digest"] if variant else "none"
    # The pinned CLI is part of the build identity: a GB ROM built by the
    # unpinned checkout's compiler is not comparable with the pinned engine.
    # The pinned CLI and engine are fixed; the template project is not.
    stamp_text = ("pinned-cli\n" + GB_ENGINE_REV + "\n" + config_text +
                  "\n" + variant_text + "\n" + project_digest())
    stamp = workdir / "build.stamp"
    rom = workdir / "rom.gb"
    noi = workdir / "rom.noi"
    if (rom.is_file() and noi.is_file() and stamp.is_file() and
            stamp.read_text() == stamp_text):
        return rom, noi

    print("gbdiff: building the GB ROM with the pinned CLI and engine {}".format(
        GB_ENGINE_REV[:12]), file=sys.stderr)
    project = workdir / "project"
    # SDCC builds temporary file names from TMPDIR into a small fixed buffer.
    # A workdir under wsc/build/gb-oracle/<config name> is long enough to
    # overflow it for the longer config names, so keep the CLI's temporary and
    # cache root short and stable per config.
    cli_tmp = cli_tmp_dir(config)
    shutil.rmtree(project, ignore_errors=True)
    shutil.rmtree(cli_tmp / "_gbsbuild", ignore_errors=True)
    ensure_dir(cli_tmp)
    shutil.copytree(ROOT / "appData" / "templates" / "gbs2", project)
    if variant:
        apply_variant(project / "project", variant)

    settings_path = project / "project" / "settings.gbsres"
    settings = json.loads(settings_path.read_text())
    settings["startSceneId"] = config["gb"]["startSceneId"]
    settings["startX"] = config["gb"]["startX"]
    settings["startY"] = config["gb"]["startY"]
    settings_path.write_text(json.dumps(settings, indent=2) + "\n")

    tools = ensure_dir(cli_tmp / "_gbstools")
    gbdk = ensure_gbdk()
    gbdk_link = tools / "gbdk"
    if gbdk_link.is_symlink() or gbdk_link.exists():
        gbdk_link.unlink()
    gbdk_link.symlink_to(gbdk)
    shutil.copyfile(ROOT / "buildTools" / "linux-x64" / "tools_version",
                    tools / "tools_version")

    pinned_cli = ensure_pinned_cli()
    env = dict(os.environ)
    env.update({
        "TMPDIR": str(cli_tmp),
        "ELECTRON_OVERRIDE_DIST_PATH": str(ROOT / "node_modules" /
                                           "electron" / "dist"),
        "ELECTRON_SKIP_BINARY_DOWNLOAD": "1",
    })
    run(["node", pinned_cli, "--verbose", "make:rom",
         project / "project.gbsproj", rom], cwd=ROOT, env=env,
        what="GB ROM build")

    rom_dir = cli_tmp / "_gbsbuild" / "build" / "rom"
    nois = sorted(rom_dir.glob("*.noi"))
    if len(nois) != 1:
        raise OracleError("expected one .noi in {}, found {}".format(
            rom_dir, len(nois)))
    shutil.copyfile(nois[0], noi)
    maps = sorted(rom_dir.glob("*.map"))
    if maps:
        shutil.copyfile(maps[0], workdir / "rom.map")

    stamp.write_text(stamp_text)
    return rom, noi


def ensure_variant_wsc_rom(variant):
    """Export a variant project and build its own gamerom build tree."""
    root = ensure_dir(BUILD / "variants" / variant["name"])
    project = root / "project"
    export = root / "export"
    build = root / "build"
    gen = root / "gen"
    rom = root / "gamerom.wsc"
    elf = build / "gamerom.elf"
    stamp = root / "export.stamp"
    digest = (variant["digest"] + ":" + compiler_digest() + ":" +
              engine_digest() + ":" + project_digest())
    exported = (export / "src" / "data" / "scene_sample_town.c").is_file()
    started = time.perf_counter()
    if not _build_allowed:
        for path in (rom, elf):
            if not path.is_file():
                raise OracleError(
                    "missing prepared variant artifact {}".format(path))
        _last_build_timings.update({"variant": variant["name"], "export": 0.0,
                                    "wsc_build": 0.0})
        return rom, elf
    if (not exported or not stamp.is_file() or
            stamp.read_text().strip() != digest):
        print("gbdiff: exporting variant {}".format(variant["name"]),
              file=sys.stderr)
        shutil.rmtree(project, ignore_errors=True)
        shutil.copytree(ROOT / "appData" / "templates" / "gbs2", project)
        apply_variant(project / "project", variant)
        env = dict(os.environ)
        env["TEMPLATE"] = str(project / "project.gbsproj")
        run([WSC_DIR / "export" / "run.sh", export], cwd=ROOT, env=env,
            what="variant export")
        stamp.write_text(digest + "\n")
    exported_at = time.perf_counter()
    ensure_dir(build)
    ensure_dir(gen)
    run([
        "make", "-C", WSC_DIR / "gamerom",
        "EXPORT_DIR={}".format(export),
        "PROJECT_DIR={}".format(project),
        "BUILDDIR={}".format(build),
        "GEN_DIR={}".format(gen),
        "ROM={}".format(rom),
    ], cwd=ROOT, what="WSC variant gamerom build")
    for path in (rom, elf):
        if not path.is_file():
            raise OracleError("missing variant artifact {}".format(path))
    _last_build_timings.update({
        "variant": variant["name"],
        "export": exported_at - started,
        "wsc_build": time.perf_counter() - exported_at,
    })
    return rom, elf


def parse_noi(path):
    symbols = {}
    for line in path.read_text(errors="replace").splitlines():
        match = re.match(r"\s*DEF\s+(\S+)\s+0x([0-9A-Fa-f]+)\s*$", line)
        if match:
            symbols[match.group(1)] = int(match.group(2), 16)
    if not symbols:
        raise OracleError("no symbols found in {}".format(path))
    return symbols


def ia16_tool(name):
    toolchain = Path(os.environ.get("WONDERFUL_TOOLCHAIN", "/opt/wonderful"))
    path = toolchain / "toolchain" / "gcc-ia16-elf" / "bin" / ("ia16-elf-" + name)
    if not path.is_file():
        raise OracleError("cannot find {} (set WONDERFUL_TOOLCHAIN)".format(path))
    return path


def wsc_symbols(elf_path):
    output = run([ia16_tool("objdump"), "-t", elf_path],
                 what="WSC objdump symbols")
    symbols = {}
    for line in output.splitlines():
        if not line or line.startswith("SYMBOL TABLE") or "\t" not in line:
            continue
        left, right = line.split("\t", 1)
        fields = left.split()
        name_fields = right.split(None, 1)
        if len(fields) < 3 or len(name_fields) != 2:
            continue
        address_text, section = fields[0], fields[-1]
        name = name_fields[1]
        if section.startswith("*"):
            continue
        base = section.rstrip("!&")
        if not (base.startswith(".bss") or base.startswith(".data") or
                base.startswith(".sbss") or base.startswith(".sdata") or
                base.startswith(".srodata") or base.startswith(".snoinit") or
                base.startswith(".iramC")):
            continue
        try:
            symbols[name] = int(address_text, 16) & 0xFFFF
        except ValueError:
            continue
    if not symbols:
        raise OracleError("no system-RAM symbols found in {}".format(elf_path))
    return symbols


def gb_ram_offset(address, ram_size):
    if 0xC000 <= address < 0xD000:
        return address - 0xC000
    if 0xD000 <= address < 0xE000:
        # SameBoy's CGB WRAM dump is eight 4 KiB banks. GBDK uses the default
        # SVBK value 1, so D000-DFFF is bank 1 in the dump.
        if ram_size >= 0x8000:
            return 0x1000 + (address - 0xD000)
        return address - 0xC000
    raise OracleError("GB symbol address 0x{:04X} is not in WRAM".format(address))


PROBE_SOURCE = """\
#include <stddef.h>
#include "gbs_types.h"
#include "actor.h"
#include "projectiles.h"

const unsigned int probe_offsets[] = {
    offsetof(actor_t, flags),
    offsetof(actor_t, pos),
    offsetof(upoint16_t, x),
    offsetof(upoint16_t, y),
    offsetof(actor_t, dir),
    offsetof(actor_t, frame),
    offsetof(actor_t, animation),
    offsetof(actor_t, move_speed),
    offsetof(actor_t, collision_group),
    sizeof(actor_t),
    MAX_ACTORS,
};

const unsigned int projectile_probe_offsets[] = {
    offsetof(projectile_t, pos),
    offsetof(upoint16_t, x),
    offsetof(upoint16_t, y),
    offsetof(projectile_t, delta_pos),
    offsetof(point16_t, x),
    offsetof(point16_t, y),
    offsetof(projectile_t, frame),
    offsetof(projectile_t, def),
    offsetof(projectile_t, next),
    sizeof(projectile_t),
    offsetof(projectile_t, def) + offsetof(projectile_def_t, life_time),
    MAX_PROJECTILES,
};
"""


def parse_probe_values(text, label, names, pattern, base):
    # Labels are prefixed by "_" in SDCC assembly. Match them at the start of
    # a line so "probe_offsets:" does not also match inside
    # "projectile_probe_offsets:".
    label_match = re.search(r"(?m)^_?" + re.escape(label), text)
    if label_match is None:
        raise OracleError("offset probe has no {} label".format(label))
    values = []
    for line in text[label_match.end():].splitlines()[1:]:
        match = re.search(pattern, line)
        if match:
            values.append(int(match.group(1), base))
        elif values:
            break
    if len(values) < len(names):
        raise OracleError("offset probe produced {} values for {}, expected "
                          "{}".format(len(values), label, len(names)))
    return dict(zip(names, values[:len(names)]))


def parse_probe_asm(path, pattern, base):
    text = path.read_text(errors="replace")
    raw = parse_probe_values(text, "probe_offsets:", FIELD_NAMES, pattern,
                             base)
    pos = raw["pos"]
    raw["x"] += pos
    raw["y"] += pos

    proj = parse_probe_values(text, "projectile_probe_offsets:",
                              PROJECTILE_FIELD_NAMES, pattern, base)
    proj_pos = proj["pos"]
    proj["x"] += proj_pos
    proj["y"] += proj_pos
    delta = proj["delta_pos"]
    proj["delta_x"] += delta
    proj["delta_y"] += delta
    for name, value in proj.items():
        raw["proj_" + name] = value
    return raw


def gb_layout(workdir, gbdk, cli_tmp):
    probe = workdir / "layout_gb.c"
    probe.write_text(PROBE_SOURCE)
    asm = workdir / "layout_gb.asm"
    engine_include = workdir / "project" / "assets" / "engine" / "include"
    data_include = cli_tmp / "_gbsbuild" / "include"
    run([
        gbdk / "bin" / "sdcc", "-msm83", "-S",
        "-D__PORT_sm83", "-D__TARGET_gb", "-DHUGE_TRACKER", "-DCGB",
        "-I" + str(gbdk / "include"),
        "-I" + str(engine_include),
        "-I" + str(data_include),
        "-o", asm, probe,
    ], what="GB offsetof probe")
    return parse_probe_asm(asm, r"\.dw\s+#0x([0-9A-Fa-f]+)", 16)


def wsc_layout(workdir):
    probe = workdir / "layout_wsc.c"
    probe.write_text(PROBE_SOURCE)
    asm = workdir / "layout_wsc.s"
    include_dirs = [
        WSC_DIR / "include",
        BUILD / "gamerom" / "include",
        ROOT / "appData" / "engine" / "gbvm" / "include",
        WSC_DIR / "host" / "include",
        BUILD / "export" / "include",
        BUILD / "gamerom" / "c18",
        BUILD / "gamerom" / "s2c",
    ]
    argv = [
        ia16_tool("gcc"), "-std=gnu11", "-ffreestanding",
        "-march=v30mz", "-mtune=v30mz", "-mregparmcall",
        "-mcmodel=medium", "-msegelf", "-mcs-jump-tables",
        "-S", "-O2", "-fno-builtin", "-Wno-unknown-pragmas",
        "-Wno-pointer-sign", "-D__WONDERFUL__", "-D__WONDERFUL_WSWAN__",
        "-DHUGE_TRACKER", "-DGBVM_ENGINE_HANDLERS",
    ]
    for path in include_dirs:
        argv.extend(["-I", path])
    argv.extend(["-include", WSC_DIR / "include" /
                 "wsc_prelude.h", "-o", asm, probe])
    run(argv, what="WSC offsetof probe")
    return parse_probe_asm(asm, r"\.(?:hword|word)\s+(-?\d+)", 10)


class Trace:
    def __init__(self, path):
        data = path.read_bytes()
        if len(data) < 20 or data[:8] != b"GBOTRACE":
            raise OracleError("{} is not a wsrun tick trace".format(path))
        version, self.tick_width, self.ram_size = struct.unpack(
            "<III", data[8:20])
        if version != 1:
            raise OracleError("unsupported trace version {}".format(version))
        self.records = {}
        offset = 20
        while offset < len(data):
            if offset + 8 > len(data):
                raise OracleError("truncated trace record in {}".format(path))
            tick, size = struct.unpack("<II", data[offset:offset + 8])
            offset += 8
            if offset + size > len(data):
                raise OracleError("truncated trace RAM in {}".format(path))
            self.records[tick] = data[offset:offset + size]
            offset += size
        if not self.records:
            raise OracleError("{} contains no ticks".format(path))

    def read(self, address, size):
        raise NotImplementedError

    def u8(self, address):
        return self.read(address, 1)

    def u16(self, address):
        return self.read(address, 2)


class GBTrace(Trace):
    def __init__(self, path):
        super().__init__(path)

    def read(self, address, size):
        offset = gb_ram_offset(address, self.ram_size)
        if offset + size > self.ram_size:
            raise OracleError("GB address 0x{:04X} leaves the RAM dump".format(
                address))
        value = 0
        for i in range(size):
            value |= self.records[self.current][offset + i] << (8 * i)
        return value


class WSCTrace(Trace):
    def __init__(self, path):
        super().__init__(path)

    def read(self, address, size):
        address &= 0xFFFF
        if address + size > self.ram_size:
            raise OracleError("WSC address 0x{:04X} leaves the RAM dump".format(
                address))
        value = 0
        for i in range(size):
            value |= self.records[self.current][address + i] << (8 * i)
        return value


class Side:
    def __init__(self, name, trace, symbols, layout, prefix):
        self.name = name
        self.trace = trace
        self.symbols = symbols
        self.layout = layout
        self.prefix = prefix

    def set_tick(self, tick):
        self.trace.current = tick

    def symbol(self, name):
        name = self.prefix + name.lstrip("_")
        if name not in self.symbols:
            raise OracleError("{} symbol {} not found".format(self.name, name))
        return self.symbols[name]

    def actor_field(self, index, field):
        base = self.symbol("actors") + index * self.layout["size"]
        return base + self.layout[field]

    def actor(self, index, field):
        return self.trace.read(self.actor_field(index, field),
                               {"x": 2, "y": 2, "dir": 1, "flags": 1,
                                "frame": 1, "animation": 1,
                                "move_speed": 1, "collision_group": 1}[field])

    def player_moving(self):
        return self.trace.u8(self.symbol("player_moving"))

    def variable(self, index):
        return self.trace.read(self.symbol("script_memory") + (index << 1), 2)

    def state_field(self, name):
        return self.trace.read(self.symbol(name), STATE_FIELDS[name])

    def projectiles(self):
        """Active projectile node addresses, in the engine's list order."""
        head = self.trace.u16(self.symbol("projectiles_active_head"))
        nodes = []
        seen = set()
        while (head and head not in seen and
               len(nodes) < self.layout["proj_max"]):
            seen.add(head)
            nodes.append(head)
            head = self.trace.u16(
                (head + self.layout["proj_next"]) & 0xFFFF)
        return nodes

    def projectile_field(self, node, field):
        size = {"x": 2, "y": 2, "delta_x": 2, "delta_y": 2,
                "frame": 1, "life_time": 1}[field]
        return self.trace.read((node + self.layout["proj_" + field]) & 0xFFFF,
                               size)

    def scroll(self, axis):
        return self.trace.u16(self.symbol("scroll_" + axis))

    def parallax_field(self, band, field):
        base = self.symbol("parallax_rows") + band * PARALLAX_ROW_SIZE
        return self.trace.u8(base + PARALLAX_FIELD_OFFSETS[field])


def trace_path(workdir, side):
    return workdir / "{}.trace".format(side)


def build_gb_args(config, rom, workdir, layout, symbols, trace,
                  sram_in=None, sram_out=None):
    start_x = int(config["gb"]["startX"]) * 256
    start_y = int(config["gb"]["startY"]) * 256
    args = [
        WSRUN, "--core", GB_CORE, "--rom", rom,
        "--frames", str(config.get("frames", 5000)),
        "--marker-timeout", str(config.get("marker_timeout", 1500)),
        "--tick", "{}:1".format(gb_ram_offset(symbols["_game_time"],
                                             0x8000)),
        "--tick-gate", "{}:1".format(gb_ram_offset(
            symbols["_vm_exception_code"], 0x8000)),
        "--max-ticks", str(config["ticks"]),
        "--trace", trace,
    ]
    player = symbols["_actors"]
    args.extend([
        "--marker", "{}:1:0".format(gb_ram_offset(symbols["_game_time"], 0x8000)),
        "--marker", "{}:2:{}".format(
            gb_ram_offset(player + layout["x"], 0x8000), start_x),
        "--marker", "{}:2:{}".format(
            gb_ram_offset(player + layout["y"], 0x8000), start_y),
    ])
    if config.get("input"):
        args.extend(["--input", config["input"], "--input-tick"])
    if sram_in:
        args.extend(["--sram-in", sram_in])
    if sram_out:
        args.extend(["--sram-out", sram_out])
    return args


def build_wsc_args(config, layout, symbols, trace, mode, pokes=(), rom=None,
                   sram_in=None, sram_out=None):
    start_x = int(config["gb"]["startX"]) * 256
    start_y = int(config["gb"]["startY"]) * 256
    marker = config["wsc"]["readySymbol"]
    args = [
        WSRUN, "--core", WSC_CORE, "--rom", rom or WSC_ROM,
        "--boot-id", str(config["wsc"]["bootId"]),
        "--frames", str(config.get("frames", 5000)),
        "--marker-timeout", str(config.get("marker_timeout", 1500)),
        "--tick", "{}:1".format(symbols["game_time"]),
        "--tick-gate", "{}:1".format(symbols["vm_exception_code"]),
        "--max-ticks", str(config["ticks"]),
        "--trace", trace,
    ]
    if mode == 160:
        args.extend(["--screen-width", "160"])
    elif mode == "vertical":
        args.extend(["--orientation", "vertical"])
    for address, width, value in pokes:
        args.extend(["--poke", "{}:{}:{}".format(address, width, value)])
    player = symbols["actors"]
    args.extend([
        "--marker", "{}:1:1".format(symbols[marker]),
        "--marker", "{}:1:0".format(symbols["game_time"]),
        "--marker", "{}:2:{}".format(player + layout["x"], start_x),
        "--marker", "{}:2:{}".format(player + layout["y"], start_y),
    ])
    wsc_input = config.get("wscInput") or config.get("input")
    if wsc_input:
        args.extend(["--input", wsc_input, "--input-tick"])
    if sram_in:
        args.extend(["--sram-in", sram_in])
    if sram_out:
        args.extend(["--sram-out", sram_out])
    return args


def read_trace(path, cls):
    return cls(path)


def excluded_actor_fields(config):
    """Per-actor field opt-ins: {actor index: {field, ...}}.

    Each entry names the actor and explains why those fields cannot match on
    this route.  This is not a general tolerance: only the listed fields of
    that one actor are skipped; every other value stays compared every tick.
    """
    result = {}
    for item in config.get("compare", {}).get("excluded", []):
        if item.get("category") == "actor_fields":
            actor = int(item["actor"])
            fields = item.get("fields", ())
            if not isinstance(fields, list) or not fields:
                raise OracleError(
                    "actor_fields exclusion for actor {} needs a field list"
                    .format(actor))
            result[actor] = set(fields)
    return result


def screen_modes(config):
    """Logical modes to run. "both" (the default) runs 160 and 224."""
    if config.get("orientation") == "vertical":
        return ("vertical",)
    width = config.get("screenWidth", "both")
    if width == "both":
        return (160, 224)
    if width in (160, 224):
        return (width,)
    raise OracleError("invalid screenWidth {!r} (expected 160, 224 or "
                      "\"both\")".format(width))


def mode_exclusions(config, mode):
    """Exclusions that apply to one width mode.

    A 160 px logical screen is the same viewport as the GB, so camera/scroll
    is compared and viewport-caused differences are not excluded.
    """
    exclusions = config.get("compare", {}).get("excluded", [])
    if mode == 160:
        return [item for item in exclusions
                if item.get("category") not in (
                    "camera_scroll", "off_screen_actor_activation")]
    return exclusions


def skip_viewport_animation_phase(config):
    """Whether an off-screen activation difference also skips frame/animation.

    Only actors whose activation was ignored because they were outside the GB
    viewport are affected, and only their animation-phase fields; position,
    direction and movement are still compared.
    """
    for item in config.get("compare", {}).get("excluded", []):
        if (item.get("category") == "off_screen_actor_activation" and
                item.get("animationPhase")):
            return True
    return False


def actor_in_gb_view(gb, wsc, position_side, index, mode):
    """Whether an actor is inside the viewport both platforms show.

    At 224 px the GB viewport is the common area.  In vertical mode the WSC
    viewport is 144x224, so only the intersection of the two world rectangles
    requires matching activation.
    """
    x = position_side.actor(index, "x")
    y = position_side.actor(index, "y")
    if x == 0 and y == 0:
        return False
    gb_left = gb.scroll("x")
    gb_top = gb.scroll("y")
    left = gb_left
    top = gb_top
    right = gb_left + 160
    bottom = gb_top + 144
    if mode == "vertical":
        wsc_left = wsc.scroll("x")
        wsc_top = wsc.scroll("y")
        left = max(left, wsc_left)
        top = max(top, wsc_top)
        right = min(right, wsc_left + 144)
        bottom = min(bottom, wsc_top + 224)
    return left <= x < right and top <= y < bottom


def camera_bounds_at(config, tick):
    """Return the camera-bounds rectangle in effect at a tick.

    Configs that exercise a bounds rectangle list one entry per phase:
    ``{"fromTick": N, "left": l, "top": t, "right": r, "bottom": b}``.
    The values are the same screen-independent pixels the compiler emits.
    """
    entries = config.get("cameraBounds")
    if not entries:
        return None
    if not isinstance(entries, list):
        raise OracleError("cameraBounds must be a list")
    current = None
    for entry in entries:
        if not isinstance(entry, dict):
            raise OracleError("cameraBounds entry is not an object")
        for key in ("fromTick", "left", "top", "right", "bottom"):
            if key not in entry:
                raise OracleError(
                    "cameraBounds entry needs {}: {!r}".format(key, entry))
        try:
            from_tick = int(entry["fromTick"])
        except (TypeError, ValueError) as exc:
            raise OracleError("invalid cameraBounds fromTick: {!r}".format(
                entry["fromTick"])) from exc
        if tick >= from_tick:
            current = entry
    if current is None:
        raise OracleError("no cameraBounds entry covers tick {}".format(tick))
    return current


def clamp(value, minimum, maximum):
    return max(minimum, min(value, maximum))


def expected_scroll(gb, rect, width, height, axis):
    """Derive the WSC scroll from GB world state and the bounds rectangle."""
    center = gb.state_field("camera_x" if axis == "x" else "camera_y") >> 5
    half = width >> 1 if axis == "x" else height >> 1
    low = rect["left"] if axis == "x" else rect["top"]
    high = rect["right"] if axis == "x" else rect["bottom"]
    limit = max(low, high - width) if axis == "x" else max(low, high - height)
    return clamp(center - half, low, limit)


def ui_settled_ticks(gb, wsc, ticks):
    """Ticks whose overlay/text state is settled and stable on both sides.

    The trace samples right after game_time changes.  The GB core runs the
    post-wait part of a modal loop inside the same frame; the WSC HAL waits
    until line 145 (C12a), so that part is sampled one frame later.  A tick
    is comparable only when both windows are at their destination with the
    text drawn and the same state is still present at the next sample, which
    excludes those transient phase ticks.
    """

    def state(side, tick):
        side.set_tick(tick)
        return (side.state_field("win_pos_x"),
                side.state_field("win_pos_y"),
                side.state_field("win_dest_pos_x"),
                side.state_field("win_dest_pos_y"),
                side.state_field("text_drawn"))

    def settled(value):
        return (value[0] == value[2] and value[1] == value[3] and
                value[4] == 1)

    result = set()
    for index, tick in enumerate(ticks[:-1]):
        next_tick = ticks[index + 1]
        gb_state = state(gb, tick)
        wsc_state = state(wsc, tick)
        if (settled(gb_state) and settled(wsc_state) and
                gb_state == state(gb, next_tick) and
                wsc_state == state(wsc, next_tick)):
            result.add(tick)
    return result


def compare_traces(config, mode, gb, wsc):
    ticks = sorted(set(gb.trace.records) & set(wsc.trace.records))
    if not ticks:
        raise OracleError("the two traces share no ticks")
    expected = config["ticks"]
    if len(ticks) < expected:
        raise OracleError("only {} of {} ticks were recorded".format(
            len(ticks), expected))
    if ticks[0] != 1 or ticks[-1] != expected:
        raise OracleError("tick sequence is {}..{}, expected 1..{}".format(
            ticks[0], ticks[-1], expected))

    fields = config.get("compare", {})
    player_fields = list(fields.get("playerFields", (
        "x", "y", "dir", "flags", "frame", "animation", "move_speed")))
    if mode == 160:
        # GB-width mode has the same viewport as the GB, so the camera and
        # scroll values are part of the comparison.
        for field in CAMERA_FIELDS:
            if field not in player_fields:
                player_fields.append(field)
    actor_fields = fields.get("actorFields", (
        "x", "y", "dir", "frame", "animation"))
    parallax_fields = fields.get("parallaxFields", ())
    projectile_fields = fields.get("projectileFields", ())
    variable_indices = fields.get("variableIndices", ())
    text_bytes = fields.get("textBytes", 0)
    vwf_bytes = fields.get("vwfBytes", 0)
    ui_when_settled = bool(fields.get("uiWhenSettled", False))
    ui_ticks = None
    if ui_when_settled or text_bytes:
        ui_ticks = ui_settled_ticks(gb, wsc, ticks) if ui_when_settled else None
    skip_actor_fields = excluded_actor_fields(config)
    skip_phase = mode != 160 and skip_viewport_animation_phase(config)
    phase_actors = set()
    skipped_phase_values = 0
    actor_count = gb.layout["count"]
    if wsc.layout["count"] != actor_count:
        raise OracleError("actor counts differ: GB {}, WSC {}".format(
            actor_count, wsc.layout["count"]))

    compared = 0
    ignored_activation = 0
    previous_wsc_scx = {}
    for tick in ticks:
        gb.set_tick(tick)
        wsc.set_tick(tick)

        for field in player_fields:
            if (ui_ticks is not None and field in UI_STATE_FIELDS
                    and tick not in ui_ticks):
                continue
            if field == "player_moving":
                a, b = gb.player_moving(), wsc.player_moving()
            elif field in STATE_FIELDS:
                a, b = gb.state_field(field), wsc.state_field(field)
            else:
                a, b = gb.actor(0, field), wsc.actor(0, field)
            compared += 1
            if a != b:
                return tick, "player." + field, a, b, compared

        if mode != 160:
            bounds = camera_bounds_at(config, tick)
            if mode == "vertical":
                if bounds is None:
                    bounds = {
                        "left": 0,
                        "top": 0,
                        "right": gb.state_field("image_width"),
                        "bottom": gb.state_field("image_height"),
                    }
                for axis, field in (("x", "scroll_x"),
                                    ("y", "scroll_y")):
                    expected = expected_scroll(gb, bounds, 144, 224, axis)
                    actual = wsc.state_field(field)
                    compared += 1
                    if expected != actual:
                        return (tick, "cameraBounds." + field, expected,
                                actual, compared)
            elif bounds:
                # The GB and WSC cameras follow the same world position;
                # only the clamp differs because the WSC viewport is wider.
                # Derive the clamped scroll from the same raw rectangle.
                for axis, field in (("x", "scroll_x"), ("y", "scroll_y")):
                    expected = expected_scroll(gb, bounds, mode, 144, axis)
                    actual = wsc.state_field(field)
                    compared += 1
                    if expected != actual:
                        return (tick, "cameraBounds." + field, expected,
                                actual, compared)

        for band in range(3):
            for field in parallax_fields:
                if field in ("scx", "shadow_scx") and mode != 160:
                    # At 224 px the WSC viewport is 64 px wider, so a band's
                    # source coordinate legitimately differs from the GB's.
                    # Derive the expected wider-viewport scroll from GB's
                    # world position and scene width, then apply the same
                    # band shift.
                    shift = gb.parallax_field(band, "shift")
                    if shift >= 128:
                        shift -= 256
                    image_w = gb.state_field("image_width")
                    if mode == 224 and image_w >= 224:
                        draw = gb.state_field("scroll_x") - 32
                        draw = max(0, min(draw, image_w - 224))
                    else:
                        # A scene narrower than the 224 px screen is centred.
                        draw = -((224 - image_w) >> 1)
                    if shift == 127:
                        expected = 0
                    elif shift < 0:
                        expected = (draw << (-shift)) & 0xFF
                    else:
                        expected = (draw >> shift) & 0xFF
                    a, b = expected, wsc.parallax_field(band, field)
                else:
                    a = gb.parallax_field(band, field)
                    b = wsc.parallax_field(band, field)
                    if (field == "scx" and mode == 160 and
                            band in previous_wsc_scx and
                            tick != ticks[0]):
                        # The WSC trace samples after the vblank copy; the GB
                        # core sample lands before it, so the live value is
                        # one tick ahead on WSC. Compare the same latch.
                        b = previous_wsc_scx[band]
                compared += 1
                if a != b:
                    return (tick, "parallax[{}].{}".format(band, field),
                            a, b, compared)

        for band in range(3):
            previous_wsc_scx[band] = wsc.parallax_field(band, "scx")

        for index in variable_indices:
            a, b = gb.variable(index), wsc.variable(index)
            compared += 1
            if a != b:
                return (tick, "variable[{}]".format(index), a, b, compared)

        if text_bytes and (ui_ticks is None or tick in ui_ticks):
            # The pinned GB engine does not export the text cursor pointer,
            # so compare the formatted text buffer itself (up to NUL) and the
            # in-flight VWF tile state.
            gb_base = gb.symbol("ui_text_data")
            wsc_base = wsc.symbol("ui_text_data")
            for index in range(min(text_bytes, 256)):
                a = gb.trace.u8(gb_base + index)
                b = wsc.trace.u8(wsc_base + index)
                compared += 1
                if a != b:
                    return (tick, "text[{}]".format(index), a, b, compared)
                if a == 0 and b == 0:
                    break

        if vwf_bytes:
            gb_base = gb.symbol("vwf_tile_data")
            wsc_base = wsc.symbol("vwf_tile_data")
            for index in range(min(vwf_bytes, 32)):
                a = gb.trace.u8(gb_base + index)
                b = wsc.trace.u8(wsc_base + index)
                compared += 1
                if a != b:
                    return (tick, "vwf_tile[{}]".format(index), a, b,
                            compared)

        if projectile_fields:
            gb_projectiles = gb.projectiles()
            wsc_projectiles = wsc.projectiles()
            compared += 1
            if len(gb_projectiles) != len(wsc_projectiles):
                return (tick, "projectiles.count", len(gb_projectiles),
                        len(wsc_projectiles), compared)
            for index, (gb_node, wsc_node) in enumerate(zip(
                    gb_projectiles, wsc_projectiles)):
                for field in projectile_fields:
                    a = gb.projectile_field(gb_node, field)
                    b = wsc.projectile_field(wsc_node, field)
                    compared += 1
                    if a != b:
                        return (tick, "projectile[{}].{}".format(index, field),
                                a, b, compared)

        for index in range(1, actor_count):
            gb_active = bool(gb.actor(index, "flags") & ACTIVE_FLAG)
            wsc_active = bool(wsc.actor(index, "flags") & ACTIVE_FLAG)
            if gb_active != wsc_active:
                # At 160 px the viewports are identical, so any activation
                # difference is a bug. At 224 the WSC's wider screen
                # intentionally activates more actors outside the GB view.
                position_side = gb if gb_active else wsc
                if mode == 160 or actor_in_gb_view(gb, wsc, position_side,
                                                    index, mode):
                    return (tick, "actor[{}].active".format(index),
                            int(gb_active), int(wsc_active), compared)
                ignored_activation += 1
                if skip_phase:
                    phase_actors.add(index)
                continue
            if not gb_active:
                continue
            for field in actor_fields:
                if field in skip_actor_fields.get(index, ()):
                    continue
                if (skip_phase and index in phase_actors and
                        field in ("frame", "animation")):
                    skipped_phase_values += 1
                    continue
                a, b = gb.actor(index, field), wsc.actor(index, field)
                compared += 1
                if a != b:
                    return (tick, "actor[{}].{}".format(index, field),
                            a, b, compared)

    return None, compared, ignored_activation, sorted(phase_actors), skipped_phase_values


def split_runs(config):
    """Return [(run_name, merged_config, run_spec)] for a config.

    A config without "runs" is one run.  A multi-run config keeps the start
    scene and marker fields at the top level (both runs must use the same
    ROM) and takes ticks, frames, input and save/load from each entry.
    """
    runs = config.get("runs")
    if not runs:
        return [("", config, {})]
    if not isinstance(runs, list) or not runs:
        raise OracleError("runs must be a non-empty list")
    result = []
    for index, item in enumerate(runs):
        if not isinstance(item, dict):
            raise OracleError("run {} is not an object".format(index))
        merged = dict(config)
        merged.pop("runs", None)
        for key in ("ticks", "frames", "input", "marker_timeout"):
            merged.pop(key, None)
            if key in item:
                merged[key] = item[key]
        if "ticks" not in merged:
            raise OracleError("run {} has no ticks".format(index))
        name = str(item.get("name", index + 1))
        result.append((name, merged, item))
    return result


def sram_path(workdir, side, stem):
    return str(workdir / ("{}-{}.sram".format(side, stem)))


def write_metrics(path, metrics):
    if not path:
        return
    path = Path(path)
    ensure_dir(path.parent)
    path.write_text(json.dumps(metrics, indent=2) + "\n")


def _run_screen_mode(config, run_config, workdir, suffix, run_name, multi,
                     mode, wsc_lay, wsc_syms, pokes, wsc_rom, run_spec,
                     gb_trace, gb_symbols, gb_lay):
    """Run one WSC width and compare it against its own copy of the GB trace."""
    wsc_trace = trace_path(workdir, "wsc{}-{}".format(suffix, mode))
    wsc_in = sram_path(workdir, "wsc", run_spec["load"]) \
        if run_spec.get("load") else None
    wsc_out = sram_path(workdir, "wsc", run_spec["save"]) \
        if run_spec.get("save") else None
    started = time.perf_counter()
    run(build_wsc_args(run_config, wsc_lay, wsc_syms, wsc_trace,
                       mode, pokes, wsc_rom, wsc_in, wsc_out),
        cwd=ROOT, what="WSC oracle run")
    wsc = Side("WSC", read_trace(wsc_trace, WSCTrace), wsc_syms,
               wsc_lay, "")
    wsc_run = time.perf_counter() - started
    started = time.perf_counter()
    gb = Side("GB", read_trace(gb_trace, GBTrace), gb_symbols, gb_lay, "_")
    result = compare_traces(run_config, mode, gb, wsc)
    compare = time.perf_counter() - started
    return {
        "mode": mode,
        "result": result,
        "wsc_run": wsc_run,
        "compare": compare,
    }


def run_pair(config, workdir, width_jobs=1, metrics_path=None):
    total_started = time.perf_counter()
    metrics = {"config": config["name"], "export": 0.0, "wsc_build": 0.0,
               "runs": []}
    _last_build_timings.clear()
    workdir = ensure_dir(workdir)
    ensure_wsrun()
    ensure_gb_core()
    variant = load_variant(config)
    if variant:
        wsc_rom, wsc_elf = ensure_variant_wsc_rom(variant)
    else:
        ensure_wsc_rom()
        wsc_rom, wsc_elf = WSC_ROM, WSC_ELF
    metrics["export"] = _last_build_timings.get("export", 0.0)
    metrics["wsc_build"] = _last_build_timings.get("wsc_build", 0.0)

    build_started = time.perf_counter()
    gbdk = ensure_gbdk()
    rom, noi = prepare_gb_project(config, workdir, variant)
    gb_symbols = parse_noi(noi)
    wsc_syms = wsc_symbols(wsc_elf)
    gb_lay = gb_layout(workdir, gbdk, cli_tmp_dir(config))
    wsc_lay = wsc_layout(workdir)
    metrics["gb_build"] = time.perf_counter() - build_started

    runs = split_runs(config)
    fields = config["compare"]
    for run_name, run_config, run_spec in runs:
        multi = len(runs) > 1
        run_metrics = {"name": run_name, "gb_run": 0.0, "modes": {}}
        metrics["runs"].append(run_metrics)
        if multi:
            print("gbdiff: run {}".format(run_name), file=sys.stderr)
        suffix = "-{}".format(run_name) if multi else ""
        gb_trace = trace_path(workdir, "gb" + suffix)
        gb_in = sram_path(workdir, "gb", run_spec["load"]) \
            if run_spec.get("load") else None
        gb_out = sram_path(workdir, "gb", run_spec["save"]) \
            if run_spec.get("save") else None
        print("gbdiff: running GB oracle ROM", file=sys.stderr)
        gb_started = time.perf_counter()
        run(build_gb_args(run_config, rom, workdir, gb_lay, gb_symbols,
                          gb_trace, gb_in, gb_out),
            cwd=ROOT, what="GB oracle run")
        run_metrics["gb_run"] = time.perf_counter() - gb_started

        pokes = []
        if config.get("rngSync"):
            # The two platforms seed the LCG differently (GB DIV_REG, WSC
            # vblank count). Copy the GB state into WSC once, after the start
            # marker and before the tick trace: the WSC platform hook uses
            # GBDK's LCG, so the sequences then match. Both seeds are plain
            # 16-bit RAM words.
            seed = gb_symbols.get("___rand_seed")  # GBDK's __rand_seed
            target = wsc_syms.get("__rand_seed")
            if seed is None or target is None:
                raise OracleError(
                    "rngSync needs GB __rand_seed and WSC __rand_seed")
            gb_start = GBTrace(gb_trace)
            gb_start.current = 1
            pokes.append((target, 2, gb_start.u16(seed)))

        modes = screen_modes(config)
        for mode in modes:
            print("gbdiff: running WSC gamerom at {}".format(
                "144x224 vertical" if mode == "vertical"
                else "{} px".format(mode)), file=sys.stderr)
        with concurrent.futures.ThreadPoolExecutor(
                max_workers=min(width_jobs, len(modes))) as pool:
            futures = [
                pool.submit(
                    _run_screen_mode, config, run_config, workdir, suffix,
                    run_name, multi, mode, wsc_lay, wsc_syms, pokes,
                    wsc_rom, run_spec, gb_trace, gb_symbols, gb_lay)
                for mode in modes
            ]
            results = []
            first_error = None
            for future in futures:
                try:
                    results.append(future.result())
                except BaseException as exc:  # report the first failure in order
                    if first_error is None:
                        first_error = exc
            if first_error is not None:
                raise first_error
        diverged = False
        for item in results:
            mode = item["mode"]
            run_metrics["modes"][str(mode)] = {
                "wsc_run": item["wsc_run"],
                "compare": item["compare"],
            }
            result = item["result"]
            label = ("[144x224]" if mode == "vertical"
                     else "[{} px]".format(mode))
            if multi:
                label = "run {} {}".format(run_name, label)
            if result[0] is not None:
                tick, field, a, b, compared = result
                print("DIVERGED {} tick {} field {}: GB={} (0x{:X}) "
                      "WSC={} (0x{:X}) after {} compared values".format(
                          label, tick, field, a, a, b, b, compared))
                run_metrics["modes"][str(mode)]["compared"] = compared
                run_metrics["modes"][str(mode)]["ok"] = False
                diverged = True
                continue

            _, compared, ignored_activation, phase_actors, skipped_phase = \
                result
            run_metrics["modes"][str(mode)].update({
                "compared": compared, "ok": True,
                "ticks": run_config["ticks"],
            })
            print("{} match: {} ticks, {} compared values".format(
                label, run_config["ticks"], compared))
        if diverged:
            metrics["total"] = time.perf_counter() - total_started
            write_metrics(metrics_path, metrics)
            return 1
        player_fields = list(fields["playerFields"])
        if mode == 160:
            player_fields.extend(f for f in CAMERA_FIELDS
                                 if f not in player_fields)
        projectile_fields = fields.get("projectileFields", ())
        variable_indices = fields.get("variableIndices", ())
        parallax_fields = fields.get("parallaxFields", ())
        print("fields: player {}; active actor {}; variables {}; "
              "projectiles {}; parallax {}".format(
                  ",".join(player_fields),
                  ",".join(fields["actorFields"]),
                  ",".join(str(i) for i in variable_indices) or "not compared",
                  ",".join(projectile_fields) or "not compared",
                  ",".join(parallax_fields) or "not compared"))
        if ignored_activation:
            print("ignored {} off-screen activation differences".format(
                ignored_activation))
        if skipped_phase:
            print("ignored {} viewport-caused animation-phase values for "
                  "actor[s] {}".format(
                      skipped_phase, ",".join(str(i) for i in phase_actors)))
        for item in mode_exclusions(config, mode):
            why = item.get("why", "")
            if item.get("category") == "actor_fields":
                print("excluded actor[{}] {} fields {} ({}).".format(
                    item["actor"], item.get("name", "unnamed"),
                    ",".join(item.get("fields", ())), why))
            else:
                print("excluded {} ({}).".format(item["category"], why))
    metrics["total"] = time.perf_counter() - total_started
    write_metrics(metrics_path, metrics)
    return 0


def run_platform_smoke(config, workdir, metrics_path=None):
    total_started = time.perf_counter()
    metrics = {"config": config["name"], "export": 0.0, "wsc_build": 0.0,
               "runs": []}
    workdir = ensure_dir(workdir)
    ensure_wsrun()
    ensure_gb_core()
    build_started = time.perf_counter()
    gbdk = ensure_gbdk()
    rom, noi = prepare_gb_project(config, workdir)
    symbols = parse_noi(noi)
    layout = gb_layout(workdir, gbdk, cli_tmp_dir(config))
    metrics["gb_build"] = time.perf_counter() - build_started
    trace = trace_path(workdir, "gb")
    gb_started = time.perf_counter()
    run(build_gb_args(config, rom, workdir, layout, symbols, trace),
        cwd=ROOT, what="GB platform smoke run")
    metrics["runs"].append({"name": "", "gb_run":
                            time.perf_counter() - gb_started, "modes": {}})
    data = GBTrace(trace)
    ys = {}
    positions = {}
    for tick in sorted(data.records):
        data.current = tick
        ys[tick] = data.u16(symbols["_actors"] + layout["y"])
        positions[tick] = (data.u16(symbols["_actors"] + layout["x"]),
                           ys[tick])
    apex = min(ys, key=lambda tick: (ys[tick], tick))
    print("platform GB-only trace: {} ticks, y range {}..{} px, apex tick {} "
          "(y={} px)".format(
              len(ys), min(ys.values()) // 32, max(ys.values()) // 32,
              apex, ys[apex] // 32))
    before = ys.get(apex - 8)
    after = ys.get(apex + 8)
    if before is None or after is None:
        raise OracleError("platform jump is not inside the trace")
    if not (before > ys[apex] < after):
        raise OracleError(
            "no jump-like y arc around tick {}: {} {} {}".format(
                apex, before, ys[apex], after))
    print("platform y arc: tick {}={} -> tick {}={} -> tick {}={} "
          "(subpixels)".format(apex - 8, before, apex, ys[apex], apex + 8,
                               after))
    metrics["total"] = time.perf_counter() - total_started
    write_metrics(metrics_path, metrics)
    return 0


def load_config(path):
    try:
        return json.loads(path.read_text())
    except (OSError, json.JSONDecodeError) as exc:
        raise OracleError("cannot read config {}: {}".format(path, exc))


def oracle_config_paths():
    return sorted(ORACLE_DIR.glob("*.json"))


def prepare_shared(configs):
    """Build everything every config shares, once.

    This runs before the config jobs: the CLI's temp/cache root and the
    variant export root are single-writer paths, and rebuilding the gamerom
    once also keeps 18 concurrent `make` processes out of one build tree.
    """
    started = time.perf_counter()
    ensure_wsrun()
    ensure_gb_core()
    ensure_gbdk()
    ensure_pinned_cli()
    ensure_wsc_rom()
    seen = set()
    for config in configs:
        variant = load_variant(config)
        if variant and variant["name"] not in seen:
            seen.add(variant["name"])
            ensure_variant_wsc_rom(variant)
    return {"prepared": time.perf_counter() - started,
            "variants": sorted(seen)}


def run_all(paths, jobs, width_jobs=None):
    """Run each config in its own process, with a log and a summary line."""
    if jobs < 1:
        raise OracleError("jobs must be at least 1")
    if width_jobs is None:
        # A width run is an independent emulator process; a config job can
        # safely use two of them. The floor keeps JOBS as the total budget.
        width_jobs = 2 if jobs >= 2 else 1
    width_jobs = max(1, min(width_jobs, jobs))
    workers = max(1, jobs // width_jobs)
    log_dir = ensure_dir(BUILD / "gb-oracle" / "logs")
    metrics_dir = ensure_dir(BUILD / "gb-oracle" / "metrics")

    configs = [load_config(path) for path in paths]
    shared = prepare_shared(configs)
    write_metrics(metrics_dir / "_shared.json", shared)

    def run_one(path):
        name = path.stem
        log = log_dir / (name + ".log")
        metrics = metrics_dir / (name + ".json")
        argv = [sys.executable, str(Path(__file__).resolve()),
                "--config", str(path), "--prepared",
                "--width-jobs", str(width_jobs), "--metrics", str(metrics)]
        if path.name == "platform.json":
            argv.append("--platform-smoke")
        started = time.perf_counter()
        with open(log, "w", encoding="utf-8") as handle:
            proc = subprocess.run(
                argv, cwd=str(ROOT), stdout=handle,
                stderr=subprocess.STDOUT, text=True)
        return name, proc.returncode, time.perf_counter() - started, log

    results = []
    with concurrent.futures.ThreadPoolExecutor(
            max_workers=min(workers, len(paths))) as pool:
        futures = {pool.submit(run_one, path): path for path in paths}
        for future in concurrent.futures.as_completed(futures):
            name, rc, elapsed, log = future.result()
            results.append((name, rc, elapsed, log))
            print("{} {} ({:.2f}s)".format(
                "PASS" if rc == 0 else "FAIL", name, elapsed))

    results.sort(key=lambda item: item[0])
    failures = [item for item in results if item[1] != 0]
    for name, _rc, _elapsed, log in failures:
        print("\n== FAILED {} (full log {}) ==".format(name, log))
        try:
            print(log.read_text())
        except OSError as exc:
            print("gbdiff: cannot read {}: {}".format(log, exc))
    passed = len(results) - len(failures)
    print("{} passed, {} failed".format(passed, len(failures)))
    return 0 if not failures else 1


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--config", default=None)
    parser.add_argument("--all", action="store_true",
                        help="run every config in wsc/oracle/")
    parser.add_argument("--jobs", type=int, default=os.cpu_count() or 1,
                        help="total concurrent config/width runs")
    parser.add_argument("--width-jobs", type=int, default=None,
                        help="screen widths to run concurrently per config")
    parser.add_argument("--prepared", action="store_true",
                        help="reuse shared builds made by gbdiff --all")
    parser.add_argument("--workdir", default=None)
    parser.add_argument("--platform-smoke", action="store_true")
    parser.add_argument("--metrics", default=None,
                        help="write per-phase timings as JSON")
    args = parser.parse_args()

    global _build_allowed
    if args.prepared:
        _build_allowed = False

    if args.all:
        if args.config:
            parser.error("--all and --config are mutually exclusive")
        try:
            return run_all(oracle_config_paths(), args.jobs,
                           args.width_jobs)
        except OracleError as exc:
            print("gbdiff: {}".format(exc), file=sys.stderr)
            return 2
    if not args.config:
        parser.error("give --config FILE or --all")

    config_path = Path(args.config)
    if not config_path.is_absolute():
        config_path = (ROOT / config_path).resolve()
    config = load_config(config_path)
    if config.get("input"):
        config["input"] = str((config_path.parent / config["input"]).resolve())
    if config.get("wscInput"):
        config["wscInput"] = str(
            (config_path.parent / config["wscInput"]).resolve())
    for run in config.get("runs", []):
        if run.get("input"):
            run["input"] = str(
                (config_path.parent / run["input"]).resolve())
    workdir = Path(args.workdir) if args.workdir else (
        BUILD / "gb-oracle" / config["name"])
    try:
        if args.platform_smoke:
            return run_platform_smoke(config, workdir, args.metrics)
        return run_pair(config, workdir, max(1, args.width_jobs),
                        args.metrics)
    except OracleError as exc:
        print("gbdiff: {}".format(exc), file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
