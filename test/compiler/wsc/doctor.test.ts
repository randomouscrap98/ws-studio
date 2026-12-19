import fs from "fs";
import os from "os";
import Path from "path";
import manifest from "../../../src/lib/compiler/wsc/wonderfulPackages.json";
import { REQUIRED_TOOLCHAIN_FILES } from "../../../src/lib/compiler/wsc/toolchain";
import {
  formatDoctorReport,
  runDoctor,
  smokeLuaScript,
  type DoctorReport,
} from "../../../src/lib/compiler/wsc/doctor";

type Manifest = {
  packages: { name: string; version: string }[];
};

const wonderfulManifest = manifest as Manifest;

const TESTED_PACKAGES: Record<string, string> = Object.fromEntries(
  wonderfulManifest.packages.map((pkg) => [pkg.name, pkg.version]),
);

let tempDirs: string[] = [];

const makeTempDir = () => {
  const dir = fs.mkdtempSync(Path.join(os.tmpdir(), "wsc-doctor-"));
  tempDirs.push(dir);
  return dir;
};

afterEach(() => {
  for (const dir of tempDirs) {
    fs.rmSync(dir, { recursive: true, force: true });
  }
  tempDirs = [];
});

const writePackageDesc = (
  root: string,
  name: string,
  version: string,
): void => {
  const dir = Path.join(root, "pacman", "db", "local", `${name}-${version}`);
  fs.mkdirSync(dir, { recursive: true });
  fs.writeFileSync(
    Path.join(dir, "desc"),
    `%NAME%\n${name}\n\n%VERSION%\n${version}\n`,
  );
};

/** Fake Wonderful tree whose syslibs package is below the tested minimum. */
const createOldSyslibsToolchainTree = (): string => {
  const root = makeTempDir();
  for (const relativeFile of REQUIRED_TOOLCHAIN_FILES) {
    const filePath = Path.join(root, relativeFile);
    fs.mkdirSync(Path.dirname(filePath), { recursive: true });
    fs.writeFileSync(filePath, "");
  }
  for (const [name, testedVersion] of Object.entries(TESTED_PACKAGES)) {
    const version =
      name === "target-wswan-syslibs" ? "0.2.0.r210.aaecdb8-1" : testedVersion;
    writePackageDesc(root, name, version);
  }
  return root;
};

test("old syslibs toolchain errors overall and skips build and smoke", async () => {
  const report = await runDoctor({
    toolchainRoot: createOldSyslibsToolchainTree(),
    pathEnv: "",
    appDataDir: makeTempDir(),
    workDir: makeTempDir(),
  });

  expect(report.checks.map((check) => check.id)).toEqual([
    "toolchain",
    "mesen",
    "mesen-libs",
    "build",
    "smoke",
  ]);
  expect(report.status).toBe("error");

  const toolchain = report.checks.find((check) => check.id === "toolchain");
  expect(toolchain?.status).toBe("error");
  expect(
    toolchain?.details?.some((m) => m.includes("target-wswan-syslibs")),
  ).toBe(true);

  expect(report.checks.find((check) => check.id === "build")?.status).toBe(
    "skipped",
  );
  expect(report.checks.find((check) => check.id === "smoke")?.status).toBe(
    "skipped",
  );
});

test("missing Mesen is an error telling the user to set a path or download", async () => {
  const report = await runDoctor({
    toolchainRoot: createOldSyslibsToolchainTree(),
    pathEnv: "",
    appDataDir: makeTempDir(),
    workDir: makeTempDir(),
  });

  const mesen = report.checks.find((check) => check.id === "mesen");
  expect(mesen?.status).toBe("error");
  expect(mesen?.message).toMatch(/set/i);
  expect(mesen?.message).toMatch(/download/i);

  expect(report.checks.find((check) => check.id === "mesen-libs")?.status).toBe(
    "skipped",
  );
});

test("smokeLuaScript stops 42 only when sys_time advances at least 30", () => {
  const script = smokeLuaScript(0x1938);
  expect(script).toContain("0x1938");
  expect(script).toContain("emu.memType.wsMemory");
  expect(script).toContain("second - first >= 30");
  expect(script).toContain("emu.stop(42)");
  expect(script).toContain("emu.stop(1)");
  expect(script).toContain("frames == 30");
  expect(script).toContain("frames == 90");
});

test("formatDoctorReport prints one line per check plus details and overall", () => {
  const report: DoctorReport = {
    status: "warn",
    checks: [
      {
        id: "toolchain",
        label: "Wonderful toolchain",
        status: "warn",
        message: "wf-lua: untested version 5.4.8-1",
        details: ["wf-lua: untested version 5.4.8-1, tested 5.4.9-1"],
      },
      {
        id: "mesen",
        label: "Mesen",
        status: "ok",
        message: "Mesen 2.1.1 (hash matches the tested build)",
      },
      {
        id: "build",
        label: "Fixture build",
        status: "skipped",
        message: "skipped because the Wonderful toolchain check failed",
      },
    ],
  };

  expect(formatDoctorReport(report)).toBe(
    [
      "[warn] Wonderful toolchain: wf-lua: untested version 5.4.8-1",
      "  wf-lua: untested version 5.4.8-1, tested 5.4.9-1",
      "[ok] Mesen: Mesen 2.1.1 (hash matches the tested build)",
      "[skipped] Fixture build: skipped because the Wonderful toolchain check failed",
      "Overall: warn",
    ].join("\n"),
  );
});
