import fs from "fs";
import os from "os";
import Path from "path";
import compile from "../../../src/lib/compiler/compileData";
import loadProject from "../../../src/lib/project/loadProjectData";
import { decompressProjectResources } from "../../../src/shared/lib/resources/compression";
import {
  parseEngineInit,
  writeBootstrap,
} from "../../../src/lib/compiler/wsc/d2c";
import {
  DEFAULT_FRAMES_PER_SECOND,
  WSC_FRAMES_PER_SECOND,
  framesPerSecondForScreenMode,
} from "../../../src/shared/lib/compiler/frames";
import type { ProjectResources } from "../../../src/shared/lib/resources/types";
import { getTestScriptHandlers } from "../../getTestScriptHandlers";
import cloneDeep from "lodash/cloneDeep";

const template = Path.resolve(
  __dirname,
  "../../../appData/templates/gbs2",
);

const temporaryDir = (): string =>
  fs.mkdtempSync(Path.join(os.tmpdir(), "gb-mode-test-"));

test("screen mode selects the default frame rate", () => {
  expect(framesPerSecondForScreenMode("full")).toBe(WSC_FRAMES_PER_SECOND);
  expect(framesPerSecondForScreenMode(undefined)).toBe(WSC_FRAMES_PER_SECOND);
  expect(framesPerSecondForScreenMode("gb")).toBe(DEFAULT_FRAMES_PER_SECOND);
});

test("a project without the setting compiles like explicit full width", async () => {
  const loaded = await loadProject(Path.join(template, "project.gbsproj"));
  const handlers = await getTestScriptHandlers();
  const resources = decompressProjectResources(loaded.resources);
  expect(resources.settings.screenMode).toBe("full");

  const source = resources as ProjectResources;
  const compileWith = async (screenMode?: "full" | "gb") => {
    const project = cloneDeep(source);
    return compile(
      {
        ...project,
        settings: { ...project.settings, screenMode },
      } as ProjectResources,
      {
        projectRoot: template,
        scriptEventHandlers: handlers,
        engineSchema: loaded.engineSchema,
        tmpPath: os.tmpdir(),
        debugEnabled: false,
        wsc: true,
        framesPerSecond: WSC_FRAMES_PER_SECOND,
        progress: () => {},
        warnings: () => {},
      },
    );
  };

  const absent = await compileWith(undefined);
  const full = await compileWith("full");
  expect(full.files).toEqual(absent.files);
  expect(absent.files["script_engine_init.s"]).not.toContain(
    "_wsc_screen_width",
  );

  const gb = await compileWith("gb");
  const label = "_wsc_screen_width::\n        .db 160\n";
  expect(gb.files["script_engine_init.s"]).toContain(label);
  const normalised = {
    ...gb.files,
    "script_engine_init.s": gb.files["script_engine_init.s"].replace(
      label,
      "",
    ),
  };
  expect(normalised).toEqual(absent.files);
});

test("d2c reads the screen width and emits the boot call only for GB mode", () => {
  const dir = temporaryDir();
  const source = Path.join(dir, "script_engine_init.s");
  fs.writeFileSync(
    source,
    [
      ".area _CODE",
      "_start_scene_x::",
      "        .dw 0",
      "_start_scene_y::",
      "        .dw 0",
      "_start_scene_dir::",
      "        .db .DIR_DOWN",
      "_start_scene::",
      "        IMPORT_FAR_PTR_DATA _scene_logo",
      "_start_player_move_speed::",
      "        .db 32",
      "_start_player_anim_tick::",
      "        .db 15",
      "_ui_fonts::",
      "        IMPORT_FAR_PTR_DATA _font",
      "_wsc_screen_width::",
      "        .db 160",
      "_script_engine_init::",
      "        VM_RET_FAR",
      "",
    ].join("\n"),
  );
  const init = parseEngineInit(source, new Map());
  expect(init.wsc_screen_width).toBe(160);

  writeBootstrap(dir, init, "product.h", new Set(["scene_logo"]));
  const bootstrap = fs.readFileSync(Path.join(dir, "bootstrap.c"), "utf8");
  expect(bootstrap).toContain('#include "hal.h"');
  expect(bootstrap).toContain("#define BOOT_SCREEN_WIDTH 160");
  expect(bootstrap).toContain("hal_screen_set_width(BOOT_SCREEN_WIDTH);");

  const plainDir = temporaryDir();
  writeBootstrap(
    plainDir,
    {
      ["start_scene"]: "scene_logo",
      ["start_scene_x"]: 0,
      globals: [],
    },
    "product.h",
    new Set(["scene_logo"]),
  );
  const plain = fs.readFileSync(
    Path.join(plainDir, "bootstrap.c"),
    "utf8",
  );
  expect(plain).not.toContain('#include "hal.h"');
  expect(plain).not.toContain("hal_screen_set_width");
});
