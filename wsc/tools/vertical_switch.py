#!/usr/bin/env python3
"""Horizontal -> vertical -> horizontal switch check.

Boots the town scene with the C35 script (boot id 20), captures a frame in
each of the three phases and checks it against a reference render in the
orientation active at that tick.  It also compares the world state before and
after the switches and reports how many vblank frames each switch took.  The
same run is repeated at 160 px to check that returning to horizontal restores
160 px rather than the display's full 224 px.
"""

import argparse
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
WSC = HERE.parent
ROOT = WSC.parent
sys.path.insert(0, str(HERE))

import boot_oracle as boot  # noqa: E402
import gbdiff  # noqa: E402
import ref_render  # noqa: E402
import vertical_visual as vv  # noqa: E402

DEFAULT_EXPORT = WSC / "build" / "export"
DEFAULT_PROJECT = ROOT / "appData" / "templates" / "gbs2"
ELF = WSC / "gamerom" / "build" / "gamerom.elf"

PHASES = ((50, 1, "horizontal"), (90, 2, "vertical"), (150, 3, "horizontal"))
RESTORE_WIDTH = 160


class SwitchError(Exception):
    pass


def crop_horizontal(raw, width):
    """Cut the logical screen out of the 224 px physical frame."""
    origin = (vv.PHYSICAL_W - width) // 2
    stride = vv.PHYSICAL_W * 3
    out = bytearray(width * vv.PHYSICAL_H * 3)
    for y in range(vv.PHYSICAL_H):
        src = y * stride + origin * 3
        dst = y * width * 3
        out[dst:dst + width * 3] = raw[src:src + width * 3]
    return out


def world_state(ram, symbols, layout, actor_count):
    state = []
    for name in ("camera_x", "camera_y", "scroll_x", "scroll_y"):
        state.append((name, vv.read_u16(ram, symbols[name])))
    for index in range(actor_count + 1):
        base = symbols["actors"] + index * layout["size"]
        state.append(("actor{}".format(index),
                      vv.read_u16(ram, base + layout["x"]),
                      vv.read_u16(ram, base + layout["y"]),
                      vv.read_u8(ram, base + layout["flags"])))
    return state


def run_phases(export, project_dir, scene, scene_meta, symbols, out_dir,
               layout, screen_width=None):
    """Capture/compare the three phases.  Returns state, frames, failures."""
    width_label = "{} px".format(screen_width) if screen_width else "224 px"
    states = {}
    switch_frames = {}
    widths = {}
    failures = 0
    for tick, expected_phase, orientation in PHASES:
        tag = "switch{}s-t{}".format(screen_width or "", tick)
        raw, ram = vv.run_wsrun(20, "horizontal", tick, out_dir, tag,
                                screen_width=screen_width)
        phase = vv.read_u8(ram, symbols["c35_phase"])
        if phase != expected_phase:
            raise SwitchError(
                "{} tick {}: phase {} (expected {})".format(
                    width_label, tick, phase, expected_phase))
        states[tick] = world_state(ram, symbols, layout,
                                   scene_meta["n_actors"])
        switch_frames[tick] = vv.read_u16(
            ram, symbols["hal_orientation_switch_frames"])
        widths[tick] = (vv.read_u16(ram, symbols["hal_screen_w_px"]),
                        vv.read_u8(ram, symbols["hal_screen_w"]))

        scenario = vv.build_reference(
            export, project_dir, scene, 112, 328, orientation,
            ram, layout, tick, init_effects={}, timer_runs=0,
            screen_width=screen_width or vv.PHYSICAL_W)
        reference_path = out_dir / (tag + ".ref")
        ref_render.render_scenario(scenario, reference_path)
        reference = reference_path.read_bytes()
        if orientation == "vertical":
            logical = vv.unrotate_vertical(raw)
            width, height = vv.LOGICAL_W, vv.LOGICAL_H
        else:
            width = screen_width or vv.PHYSICAL_W
            height = vv.PHYSICAL_H
            logical = raw if width == vv.PHYSICAL_W \
                else crop_horizontal(raw, width)
        try:
            vv.compare_frames(logical, reference, width, tick)
            print("{}: tick {} phase {} {} {}x{} exact match".format(
                width_label, tick, phase, orientation, width, height))
        except vv.VisualError as exc:
            failures += 1
            print("{}: tick {} phase {}: {}".format(
                width_label, tick, phase, exc))
    return states, switch_frames, widths, failures


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--export", default=str(DEFAULT_EXPORT))
    parser.add_argument("--project-dir", default=str(DEFAULT_PROJECT))
    parser.add_argument("--workdir", default=str(vv.WORKDIR / "switch"))
    args = parser.parse_args(argv)

    try:
        export = boot.ExportData(args.export)
        out_dir = Path(args.workdir)
        out_dir.mkdir(parents=True, exist_ok=True)
        layout = gbdiff.wsc_layout(out_dir)

        scene = "scene_sample_town"
        scene_meta = export.scene(scene)
        symbols = {
            name: boot.elf_symbol_address(ELF, name)
            for name in ("scroll_x", "scroll_y", "scroll_center_x",
                         "scroll_center_y", "camera_x", "camera_y", "actors",
                         "actors_len", "c35_phase", "hal_screen_w_px",
                         "hal_screen_w", "hal_orientation_switch_frames")
        }

        failures = 0
        states, switch_frames, widths, phase_failures = run_phases(
            export, args.project_dir, scene, scene_meta, symbols, out_dir,
            layout)
        failures += phase_failures

        # Compare against the same tick of a control run whose script only
        # idles: the town's actor update scripts evolve over time, so this
        # isolates any state change caused by the switches themselves.
        _, control_ram = vv.run_wsrun(21, "horizontal", 150, out_dir,
                                      "switch-control-t150")
        control = world_state(control_ram, symbols, layout,
                              scene_meta["n_actors"])
        if states[150] != control:
            failures += 1
            print("switches changed world state at tick 150")
            for switched, idle in zip(states[150], control):
                if switched != idle:
                    print("  switched {} != idle {}".format(switched, idle))
        else:
            print("world state at tick 150 matches the no-switch control "
                  "({} actors + camera/scroll)".format(
                      scene_meta["n_actors"]))

        print("switch time: horizontal -> vertical {} frames, "
              "vertical -> horizontal {} frames".format(
                  switch_frames[90], switch_frames[150]))

        # A 160 px game must return to 160 px, not the display's 224 px.
        small_states, small_frames, small_widths, small_failures = \
            run_phases(export, args.project_dir, scene, scene_meta, symbols,
                       out_dir, layout, screen_width=RESTORE_WIDTH)
        failures += small_failures
        expected_widths = ((1, RESTORE_WIDTH, RESTORE_WIDTH // 8),
                           (2, vv.LOGICAL_W, vv.LOGICAL_W // 8),
                           (3, RESTORE_WIDTH, RESTORE_WIDTH // 8))
        for tick, phase, orientation in PHASES:
            expected = expected_widths[phase - 1][1:]
            if small_widths[tick] != expected:
                failures += 1
                print("{} px: phase {} width {} (expected {})".format(
                    RESTORE_WIDTH, phase, small_widths[tick], expected))
        if not failures:
            print("width {} -> {} -> {} restored".format(
                small_widths[50][0], small_widths[90][0],
                small_widths[150][0]))

        _, small_control_ram = vv.run_wsrun(
            21, "horizontal", 150, out_dir, "switch-control160-t150",
            screen_width=RESTORE_WIDTH)
        small_control = world_state(small_control_ram, symbols, layout,
                                    scene_meta["n_actors"])
        if small_states[150] != small_control:
            failures += 1
            print("{} px switches changed world state at tick 150".format(
                RESTORE_WIDTH))
            for switched, idle in zip(small_states[150], small_control):
                if switched != idle:
                    print("  switched {} != idle {}".format(switched, idle))
        else:
            print("{} px world state at tick 150 matches the no-switch "
                  "control".format(RESTORE_WIDTH))

        print("{} px switch time: horizontal -> vertical {} frames, "
              "vertical -> horizontal {} frames".format(
                  RESTORE_WIDTH, small_frames[90], small_frames[150]))

        if failures:
            print("FAIL vertical-switch: {} check(s) failed".format(failures))
            return 1
        print("PASS vertical-switch")
        return 0
    except (SwitchError, vv.VisualError, boot.OracleError, OSError,
            KeyError, ValueError) as exc:
        print("vertical_switch: {}".format(exc), file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
