/**
 * Editor Build == make:wsc. Drives the build worker's entry (what the editor's
 * "Build ROM" runs, minus Electron) on gbs2 and requires the .wsc to be
 * byte-identical to the CLI's make:wsc output for the same project.
 *
 * Real toolchain build (about a minute), so opt-in:
 *   WSC_EDITOR_BUILD_TEST=1 npx jest test/wsc-integration
 * or `make -C wsc editor-build`.
 */
import fs from "fs-extra";
import os from "os";
import Path from "path";
import { execFileSync } from "child_process";
import { buildProject } from "lib/compiler/buildWorker";
import loadProject from "lib/project/loadProjectData";
import { loadEngineSchema } from "lib/project/loadEngineSchema";
import { decompressProjectResources } from "shared/lib/resources/compression";
import { resolveToolchainRoot } from "lib/compiler/wsc/toolchain";

jest.mock("worker_threads", () => ({
  parentPort: null,
  workerData: {},
  isMainThread: true,
  threadId: 1,
}));

const repo = Path.resolve(__dirname, "../..");
const projectFile = Path.join(
  repo,
  "appData",
  "templates",
  "gbs2",
  "project.gbsproj",
);
const enabled = process.env.WSC_EDITOR_BUILD_TEST === "1";

// webpack's DefinePlugin supplies this in the app and CLI bundles.
(global as typeof globalThis & { RELEASE_VERSION: string }).RELEASE_VERSION =
  fs.readJsonSync(Path.join(repo, "package.json")).version.replace(/-rc.*/, "");

(enabled ? test : test.skip)(
  "editor build of gbs2 matches make:wsc byte for byte",
  async () => {
    const work = await fs.mkdtemp(Path.join(os.tmpdir(), "wsc-editor-build-"));
    try {
      const projectRoot = Path.dirname(projectFile);
      const loaded = await loadProject(projectFile);
      const project = decompressProjectResources(loaded.resources);
      const outputRoot = Path.join(work, "editor");
      const romPath = Path.join(outputRoot, "build", "rom", "game.wsc");

      // The options main.ts's project:build passes for a "rom" build.
      const result = await buildProject({
        project,
        buildType: "rom",
        projectRoot,
        engineSchema: await loadEngineSchema(projectRoot),
        tmpPath: work,
        outputRoot,
        romFilename: "game.wsc",
        make: true,
        debugEnabled: false,
        wscBuild: {
          projectFile,
          toolchainRoot: resolveToolchainRoot({
            env: process.env.WONDERFUL_TOOLCHAIN,
          }).root,
          romPath,
        },
        l10nData: {},
      });
      expect(result.status === "failed" ? result.error : result.status).toBe(
        "success",
      );

      const cliRom = Path.join(work, "cli.wsc");
      execFileSync(
        Path.join(repo, "wsc", "tools", "build_product.sh"),
        [projectFile, cliRom, Path.join(work, "cli-state")],
        { stdio: "inherit" },
      );

      const editor = await fs.readFile(romPath);
      const cli = await fs.readFile(cliRom);
      expect(editor.length).toBe(cli.length);
      expect(editor.equals(cli)).toBe(true);
    } finally {
      await fs.remove(work);
    }
  },
  600000,
);
