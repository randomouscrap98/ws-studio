/**
 * Doctor end-to-end (real Wonderful toolchain + real Mesen, downloaded into
 * a temp app-data dir): the full runDoctor pipeline must pass its smoke
 * test, and runMesenSmoke must fail on a ROM that never runs the GB Studio
 * engine. Opt-in, like editorBuild.test.ts:
 *   WSC_DOCTOR_TEST=1 npx jest test/wsc-integration/doctor.test.ts
 * or `make -C wsc doctor`.
 */
import fs from "fs-extra";
import os from "os";
import Path from "path";
import { execFileSync } from "child_process";
import { resolveToolchainRoot } from "lib/compiler/wsc/toolchain";
import { resolveWscRoot } from "lib/compiler/wsc/buildWsc";
import { buildWscProject } from "lib/compiler/wsc/buildWscProject";
import { downloadMesen } from "lib/compiler/wsc/mesen";
import { runDoctor, runMesenSmoke } from "lib/compiler/wsc/doctor";
import type { BuildWorkerData } from "lib/compiler/buildWorker";

jest.mock("worker_threads", () => ({
  parentPort: null,
  workerData: {},
  isMainThread: true,
  threadId: 1,
}));

// buildRunner spawns a real Worker on the bundled buildWorker.js, which
// does not exist under jest; run the same buildProject in-process instead
// (the editorBuild test drives buildProject directly for the same reason).
jest.mock("lib/compiler/buildRunner", () => {
  const { buildProject } = jest.requireActual("lib/compiler/buildWorker");
  return {
    buildRunner: (
      options: BuildWorkerData & {
        progress: (message: string) => void;
        warnings: (message: string) => void;
      },
    ) => {
      const { progress: _progress, warnings: _warnings, ...data } = options;
      return {
        result: buildProject({ ...data, l10nData: {} }),
        kill: () => undefined,
      };
    },
  };
});

const repoRoot = Path.resolve(__dirname, "../..");
const enabled = process.env.WSC_DOCTOR_TEST === "1";

(global as typeof globalThis & { RELEASE_VERSION: string }).RELEASE_VERSION = fs
  .readJsonSync(Path.join(repoRoot, "package.json"))
  .version.replace(/-rc.*/, "");

const toolchainRoot = resolveToolchainRoot({
  env: process.env.WONDERFUL_TOOLCHAIN,
}).root;

(enabled ? test : test.skip)(
  "doctor end-to-end: overall not error, smoke ok",
  async () => {
    const work = await fs.mkdtemp(Path.join(os.tmpdir(), "wsc-doctor-"));
    try {
      const appDataDir = Path.join(work, "app-data");
      const mesenPath = await downloadMesen({ appDataDir });

      const report = await runDoctor({
        toolchainRoot,
        mesenSetting: mesenPath,
        appDataDir,
        workDir: Path.join(work, "doctor-work"),
      });

      const byId = (id: string) =>
        report.checks.find((check) => check.id === id);
      expect(byId("toolchain")?.status).not.toBe("error");
      expect(byId("mesen")?.status).not.toBe("error");
      expect(byId("mesen-libs")?.status).toBe("ok");
      expect(byId("build")?.status).toBe("ok");
      // The point of the doctor: the built ROM's engine really runs.
      expect(byId("smoke")?.status).toBe("ok");
      expect(report.status).not.toBe("error");
    } finally {
      await fs.remove(work);
    }
  },
  600000,
);

(enabled ? test : test.skip)(
  "smoke fails on a ROM that never runs the engine (hello)",
  async () => {
    const work = await fs.mkdtemp(Path.join(os.tmpdir(), "wsc-doctor-neg-"));
    try {
      const appDataDir = Path.join(work, "app-data");
      const mesenPath = await downloadMesen({ appDataDir });

      // A real product build supplies the sys_time ELF address. The hello
      // ROM (wsc/hello, a bare Wonderful toolchain program with no GB
      // Studio engine) never writes that address, so its frame counter
      // cannot advance and the smoke Lua must stop(1), not stop(42). This
      // is the "engine never runs" ROM: pairing it with the product ELF is
      // deliberate, since hello's own ELF has no sys_time symbol at all.
      const fixture = Path.join(
        resolveWscRoot(),
        "wsc",
        "doctor",
        "project",
        "project.gbsproj",
      );
      const built = await buildWscProject({
        projectFile: fixture,
        destination: Path.join(work, "product.wsc"),
        toolchainRoot,
        tmpPath: Path.join(work, "tmp"),
        stateDir: Path.join(work, "state"),
        progress: () => undefined,
        warnings: () => undefined,
        exportProgress: () => undefined,
        exportWarnings: () => undefined,
      });

      const helloSrc = Path.join(repoRoot, "wsc", "hello");
      const helloDir = Path.join(work, "hello");
      await fs.copy(helloSrc, helloDir, {
        filter: (src) => !src.includes(`${Path.sep}build`),
      });
      execFileSync("make", ["-C", helloDir], {
        env: { ...process.env, WONDERFUL_TOOLCHAIN: toolchainRoot },
        stdio: "inherit",
      });
      const helloRom = Path.join(helloDir, "hello.wsc");
      expect(await fs.pathExists(helloRom)).toBe(true);

      const smoke = await runMesenSmoke({
        mesenPath,
        romPath: helloRom,
        elfPath: built.elfPath,
        toolchainRoot,
        configHome: Path.join(work, "mesen-config"),
        timeoutSeconds: 30,
      });
      expect(smoke.status).toBe("error");
    } finally {
      await fs.remove(work);
    }
  },
  600000,
);
