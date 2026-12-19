import fs from "fs";
import os from "os";
import Path from "path";
import {
  decideMesenLaunch,
  isAutoMesenSetting,
  normalizeMesenSetting,
  resolveMesenForPlay,
} from "../../../src/lib/compiler/wsc/mesenPlay";
import { mesenDownloadDir } from "../../../src/lib/compiler/wsc/mesen";
import { SYSTEM_DEFAULT_APP } from "../../../src/consts";

let tempDirs: string[] = [];

const makeTempDir = () => {
  const dir = fs.mkdtempSync(Path.join(os.tmpdir(), "mesen-play-test-"));
  tempDirs.push(dir);
  return dir;
};

afterEach(() => {
  for (const dir of tempDirs) {
    fs.rmSync(dir, { recursive: true, force: true });
  }
  tempDirs = [];
});

const writeExecutable = (filePath: string) => {
  fs.mkdirSync(Path.dirname(filePath), { recursive: true });
  fs.writeFileSync(filePath, "fake mesen\n");
  fs.chmodSync(filePath, 0o755);
};

test("legacy binjgb setting ('') normalises to auto-detect", () => {
  expect(normalizeMesenSetting("")).toBeUndefined();
  expect(isAutoMesenSetting("")).toBe(true);
});

test("legacy system-default setting normalises to auto-detect", () => {
  expect(normalizeMesenSetting(SYSTEM_DEFAULT_APP)).toBeUndefined();
  expect(normalizeMesenSetting(`  ${SYSTEM_DEFAULT_APP}  `)).toBeUndefined();
  expect(isAutoMesenSetting(SYSTEM_DEFAULT_APP)).toBe(true);
});

test("blank and non-string settings normalise to auto-detect", () => {
  expect(normalizeMesenSetting("   ")).toBeUndefined();
  expect(normalizeMesenSetting(undefined)).toBeUndefined();
  expect(normalizeMesenSetting(null)).toBeUndefined();
  expect(normalizeMesenSetting(42)).toBeUndefined();
});

test("an explicit Mesen path setting is kept (trimmed)", () => {
  expect(normalizeMesenSetting("  /opt/Mesen  ")).toBe("/opt/Mesen");
  expect(isAutoMesenSetting("/opt/Mesen")).toBe(false);
});

test("legacy settings resolve Mesen from PATH", () => {
  const appDataDir = makeTempDir();
  const binDir = makeTempDir();
  writeExecutable(Path.join(binDir, "Mesen"));

  for (const setting of ["", SYSTEM_DEFAULT_APP]) {
    expect(
      resolveMesenForPlay({
        setting,
        pathEnv: binDir,
        appDataDir,
      }),
    ).toEqual({ path: Path.join(binDir, "Mesen"), source: "path" });
  }
});

test("legacy settings resolve the downloaded copy when PATH has no Mesen", () => {
  const appDataDir = makeTempDir();
  const downloaded = Path.join(mesenDownloadDir(appDataDir), "Mesen");
  writeExecutable(downloaded);

  for (const setting of ["", SYSTEM_DEFAULT_APP]) {
    expect(resolveMesenForPlay({ setting, pathEnv: "", appDataDir })).toEqual({
      path: downloaded,
      source: "download",
    });
  }
});

test("an explicit setting wins over PATH and the downloaded copy", () => {
  const appDataDir = makeTempDir();
  const binDir = makeTempDir();
  writeExecutable(Path.join(binDir, "Mesen"));
  writeExecutable(Path.join(mesenDownloadDir(appDataDir), "Mesen"));
  const custom = Path.join(makeTempDir(), "my-mesen");

  expect(
    resolveMesenForPlay({
      setting: custom,
      pathEnv: binDir,
      appDataDir,
    }),
  ).toEqual({ path: Path.resolve(custom), source: "setting" });
});

test("decideMesenLaunch: ok check launches", () => {
  expect(
    decideMesenLaunch({ path: "/x/Mesen", status: "ok", message: "ok" }),
  ).toEqual({ launch: true, level: "ok", message: "ok" });
});

test("decideMesenLaunch: warn check still launches with a warning", () => {
  const decision = decideMesenLaunch({
    path: "/x/Mesen",
    status: "warn",
    message: "Unrecognised Mesen build",
  });
  expect(decision).toEqual({
    launch: true,
    level: "warn",
    message: "Unrecognised Mesen build",
  });
});

test("decideMesenLaunch: error check does not launch", () => {
  const decision = decideMesenLaunch({
    path: "/x/Mesen",
    status: "error",
    message: "Mesen binary not found: /x/Mesen",
  });
  expect(decision.launch).toBe(false);
  expect(decision.level).toBe("error");
});

test("decideMesenLaunch: missing shared libraries do not launch and are named", () => {
  const decision = decideMesenLaunch(
    { path: "/x/Mesen", status: "ok", message: "ok" },
    ["libfoo.so", "libbar.so"],
  );
  expect(decision.launch).toBe(false);
  expect(decision.level).toBe("error");
  expect(decision.message).toContain("libfoo.so");
  expect(decision.message).toContain("libbar.so");
});
