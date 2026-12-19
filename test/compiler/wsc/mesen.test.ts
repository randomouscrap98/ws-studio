import crypto from "crypto";
import fs from "fs";
import os from "os";
import Path from "path";
import AdmZip from "adm-zip";
import {
  checkMesenVersion,
  downloadMesen,
  findMissingSharedLibs,
  findSystemLibstdcxx,
  installMesenZip,
  MESEN_RELEASE,
  mesenDownloadDir,
  mesenLaunchCommand,
  mesenNativeLibs,
  mesenProcessEnv,
  mesenTestRunnerCommand,
  resolveMesenPath,
  seedMesenConfig,
} from "../../../src/lib/compiler/wsc/mesen";

let tempDirs: string[] = [];

const makeTempDir = () => {
  const dir = fs.mkdtempSync(Path.join(os.tmpdir(), "mesen-test-"));
  tempDirs.push(dir);
  return dir;
};

afterEach(() => {
  for (const dir of tempDirs) {
    fs.rmSync(dir, { recursive: true, force: true });
  }
  tempDirs = [];
});

const sha256Of = (data: Buffer | string): string =>
  crypto.createHash("sha256").update(data).digest("hex");

const writeExecutable = (filePath: string, contents = "fake mesen\n") => {
  fs.mkdirSync(Path.dirname(filePath), { recursive: true });
  fs.writeFileSync(filePath, contents);
  fs.chmodSync(filePath, 0o755);
};

const makeZip = (zipPath: string, entries: Record<string, string>): Buffer => {
  const zip = new AdmZip();
  for (const [name, contents] of Object.entries(entries)) {
    zip.addFile(name, Buffer.from(contents));
  }
  const buffer = zip.toBuffer();
  fs.mkdirSync(Path.dirname(zipPath), { recursive: true });
  fs.writeFileSync(zipPath, buffer);
  return buffer;
};

test("MESEN_RELEASE matches the pinned 2.1.1 Linux x64 release", () => {
  expect(MESEN_RELEASE).toEqual({
    version: "2.1.1",
    url: "https://github.com/SourMesen/Mesen2/releases/download/2.1.1/Mesen_2.1.1_Linux_x64.zip",
    zipSha256:
      "7a9947575cc198209f743fef83fb2b702b786ea705506bdf3f2aea01ab7c1ce9",
    binaryName: "Mesen",
    binarySha256:
      "ae43f1438282aaaff90a009aa8ada648bc5d631b070656285d7de9cbff513b41",
  });
  expect(mesenDownloadDir("/appData")).toBe(
    Path.join("/appData", "mesen", "2.1.1"),
  );
});

test("resolveMesenPath: setting beats PATH beats download dir", () => {
  const root = makeTempDir();
  const pathDir = Path.join(root, "bin");
  const appDataDir = Path.join(root, "appData");
  writeExecutable(Path.join(pathDir, "Mesen"));
  writeExecutable(Path.join(mesenDownloadDir(appDataDir), "Mesen"));

  expect(
    resolveMesenPath({
      setting: Path.join(root, "custom", "Mesen"),
      pathEnv: pathDir,
      appDataDir,
    }),
  ).toEqual({
    path: Path.join(root, "custom", "Mesen"),
    source: "setting",
  });

  expect(resolveMesenPath({ pathEnv: pathDir, appDataDir })).toEqual({
    path: Path.join(pathDir, "Mesen"),
    source: "path",
  });

  expect(resolveMesenPath({ appDataDir })).toEqual({
    path: Path.join(mesenDownloadDir(appDataDir), "Mesen"),
    source: "download",
  });
});

test("resolveMesenPath: blank setting ignored, missing setting file still returned", () => {
  const root = makeTempDir();
  const appDataDir = Path.join(root, "appData");
  expect(
    resolveMesenPath({ setting: "   ", pathEnv: "", appDataDir }),
  ).toBeUndefined();
  expect(
    resolveMesenPath({
      setting: Path.join(root, "nope", "Mesen"),
      appDataDir,
    }),
  ).toEqual({ path: Path.join(root, "nope", "Mesen"), source: "setting" });
});

test("resolveMesenPath: Mesen before mesen, non-executable entries skipped", () => {
  const root = makeTempDir();
  const first = Path.join(root, "first");
  const second = Path.join(root, "second");
  const appDataDir = Path.join(root, "appData");

  // Lowercase name in the first dir, capitalised name in the second.
  writeExecutable(Path.join(first, "mesen"));
  writeExecutable(Path.join(second, "Mesen"));
  // A non-executable Mesen in the first dir must not shadow the second.
  fs.mkdirSync(first, { recursive: true });
  fs.writeFileSync(Path.join(first, "Mesen"), "not executable\n");

  const pathEnv = [first, second].join(Path.delimiter);
  expect(resolveMesenPath({ pathEnv, appDataDir })).toEqual({
    path: Path.join(second, "Mesen"),
    source: "path",
  });

  // With only the lowercase name available it is used.
  fs.rmSync(Path.join(second, "Mesen"));
  expect(resolveMesenPath({ pathEnv, appDataDir })).toEqual({
    path: Path.join(first, "mesen"),
    source: "path",
  });

  // Nothing executable anywhere and no download -> undefined.
  fs.rmSync(Path.join(first, "mesen"));
  expect(resolveMesenPath({ pathEnv, appDataDir })).toBeUndefined();
});

test("installMesenZip: hash mismatch rejects and destDir is not created", async () => {
  const root = makeTempDir();
  const zipPath = Path.join(root, "Mesen.zip");
  makeZip(zipPath, { Mesen: "fake mesen\n" });
  const destDir = Path.join(root, "mesen", "2.1.1");

  await expect(
    installMesenZip({ zipPath, destDir, expectedSha256: "0".repeat(64) }),
  ).rejects.toThrow(/expected 0{64}/);
  await expect(
    installMesenZip({ zipPath, destDir, expectedSha256: "0".repeat(64) }),
  ).rejects.toThrow(new RegExp(sha256Of(fs.readFileSync(zipPath))));
  expect(fs.existsSync(destDir)).toBe(false);
});

test("installMesenZip: hash mismatch leaves an existing destDir untouched", async () => {
  const root = makeTempDir();
  const zipPath = Path.join(root, "Mesen.zip");
  makeZip(zipPath, { Mesen: "fake mesen\n" });
  const destDir = Path.join(root, "mesen", "2.1.1");
  writeExecutable(Path.join(destDir, "Mesen"), "old build\n");
  fs.writeFileSync(Path.join(destDir, "keep.txt"), "keep\n");

  await expect(
    installMesenZip({ zipPath, destDir, expectedSha256: "f".repeat(64) }),
  ).rejects.toThrow(/SHA-256 mismatch/);
  expect(fs.readFileSync(Path.join(destDir, "Mesen"), "utf8")).toBe(
    "old build\n",
  );
  expect(fs.readFileSync(Path.join(destDir, "keep.txt"), "utf8")).toBe(
    "keep\n",
  );
});

test("installMesenZip: good zip installs an executable binary, replacing destDir", async () => {
  const root = makeTempDir();
  const zipPath = Path.join(root, "Mesen.zip");
  const zipBuffer = makeZip(zipPath, { Mesen: "fake mesen\n" });
  const destDir = Path.join(root, "mesen", "2.1.1");
  writeExecutable(Path.join(destDir, "Mesen"), "old build\n");

  const binaryPath = await installMesenZip({
    zipPath,
    destDir,
    expectedSha256: sha256Of(zipBuffer),
  });

  expect(binaryPath).toBe(Path.join(destDir, "Mesen"));
  expect(fs.readFileSync(binaryPath, "utf8")).toBe("fake mesen\n");
  expect(fs.statSync(binaryPath).mode & 0o777).toBe(0o755);
  expect(fs.accessSync(binaryPath, fs.constants.X_OK)).toBeUndefined();
});

test("installMesenZip: zip missing the binary rejects", async () => {
  const root = makeTempDir();
  const zipPath = Path.join(root, "Mesen.zip");
  const zipBuffer = makeZip(zipPath, { SomethingElse: "nope\n" });
  const destDir = Path.join(root, "mesen", "2.1.1");

  await expect(
    installMesenZip({
      zipPath,
      destDir,
      expectedSha256: sha256Of(zipBuffer),
    }),
  ).rejects.toThrow(/does not contain Mesen/);
  expect(fs.existsSync(destDir)).toBe(false);
});

test("checkMesenVersion: ok, warn and error", () => {
  const root = makeTempDir();
  const binPath = Path.join(root, "Mesen");
  writeExecutable(binPath, "fake mesen\n");
  const hash = sha256Of("fake mesen\n");

  expect(checkMesenVersion(binPath, hash)).toEqual({
    path: binPath,
    status: "ok",
    version: "2.1.1",
    message: expect.stringContaining("2.1.1"),
  });

  const warn = checkMesenVersion(binPath, "0".repeat(64));
  expect(warn.status).toBe("warn");
  expect(warn.version).toBeUndefined();
  expect(warn.message).toMatch(/unrecognised Mesen build.*tested 2\.1\.1/i);

  const missing = checkMesenVersion(Path.join(root, "missing"));
  expect(missing.status).toBe("error");
  expect(missing.message).toMatch(/not found/);

  const dir = checkMesenVersion(root);
  expect(dir.status).toBe("error");
  expect(dir.message).toMatch(/not a regular file/);

  const notExecutable = Path.join(root, "mesen-noexec");
  fs.writeFileSync(notExecutable, "fake mesen\n");
  fs.chmodSync(notExecutable, 0o644);
  const noexec = checkMesenVersion(notExecutable, hash);
  expect(noexec.status).toBe("error");
  expect(noexec.message).toMatch(/not executable/);
});

test("launch and test-runner argv", () => {
  expect(mesenLaunchCommand("/opt/Mesen", "/roms/game.wsc")).toEqual({
    command: "/opt/Mesen",
    args: ["/roms/game.wsc"],
  });
  expect(
    mesenLaunchCommand("/opt/Mesen", "/roms/game.wsc", { fullscreen: true }),
  ).toEqual({
    command: "/opt/Mesen",
    args: ["--fullscreen", "/roms/game.wsc"],
  });
  expect(
    mesenTestRunnerCommand(
      "/opt/Mesen",
      "/tmp/smoke.lua",
      "/roms/game.wsc",
      20,
    ),
  ).toEqual({
    command: "/opt/Mesen",
    args: [
      "--testRunner",
      "--timeout=20",
      "--enableStdout",
      "/tmp/smoke.lua",
      "/roms/game.wsc",
    ],
  });
});

test("findMissingSharedLibs parses injected ldd output", async () => {
  const lddOutput = [
    "\tlinux-vdso.so.1 (0x00007ffd)",
    "\tlibz.so.1 => /usr/lib/libz.so.1 (0x00007f00)",
    "\tlibSDL2-2.0.so.0 => not found",
    "\tlibfoo.so.9 => not found (0x00007000)",
    "\tlibc.so.6 => /usr/lib/libc.so.6 (0x00007f80)",
    "",
  ].join("\n");

  await expect(
    findMissingSharedLibs("/fake/Mesen", async () => lddOutput),
  ).resolves.toEqual(["libSDL2-2.0.so.0", "libfoo.so.9"]);

  await expect(
    findMissingSharedLibs("/fake/Mesen", async () => {
      throw new Error("ldd failed for /fake/Mesen: not a dynamic executable");
    }),
  ).rejects.toThrow(/not a dynamic executable/);
});

test("downloadMesen with injected fetch installs and removes the temp file", async () => {
  const root = makeTempDir();
  const appDataDir = Path.join(root, "appData");
  const zipBuffer = makeZip(Path.join(root, "fixture.zip"), {
    Mesen: "fake mesen\n",
  });

  const tmpBefore = new Set(
    fs.readdirSync(os.tmpdir()).filter((n) => n.startsWith("mesen-download-")),
  );

  let fetchedUrl: string | undefined;
  const fetchImpl = (async (url: string | URL | Request) => {
    fetchedUrl = String(url);
    return new Response(new Uint8Array(zipBuffer), { status: 200 });
  }) as typeof fetch;

  const binaryPath = await downloadMesen({
    appDataDir,
    url: "https://example.invalid/Mesen.zip",
    expectedSha256: sha256Of(zipBuffer),
    fetchImpl,
  });

  expect(fetchedUrl).toBe("https://example.invalid/Mesen.zip");
  expect(binaryPath).toBe(Path.join(mesenDownloadDir(appDataDir), "Mesen"));
  expect(fs.readFileSync(binaryPath, "utf8")).toBe("fake mesen\n");
  expect(fs.statSync(binaryPath).mode & 0o777).toBe(0o755);

  const tmpAfter = fs
    .readdirSync(os.tmpdir())
    .filter((n) => n.startsWith("mesen-download-") && !tmpBefore.has(n));
  expect(tmpAfter).toEqual([]);
});

test("downloadMesen removes the temp file on hash mismatch", async () => {
  const root = makeTempDir();
  const appDataDir = Path.join(root, "appData");
  const zipBuffer = makeZip(Path.join(root, "fixture.zip"), {
    Mesen: "fake mesen\n",
  });
  const fetchImpl = (async () =>
    new Response(new Uint8Array(zipBuffer), { status: 200 })) as typeof fetch;

  await expect(
    downloadMesen({
      appDataDir,
      expectedSha256: "0".repeat(64),
      fetchImpl,
    }),
  ).rejects.toThrow(/SHA-256 mismatch/);
  expect(fs.existsSync(mesenDownloadDir(appDataDir))).toBe(false);
});

test("findSystemLibstdcxx returns the first existing regular file", () => {
  const root = makeTempDir();
  const first = Path.join(root, "libstdc++.so.6");
  const second = Path.join(root, "other", "libstdc++.so.6");
  writeExecutable(second, "lib\n");

  expect(findSystemLibstdcxx([Path.join(root, "missing"), root, second])).toBe(
    second,
  );

  writeExecutable(first, "lib\n");
  expect(findSystemLibstdcxx([first, second])).toBe(first);
  expect(findSystemLibstdcxx([Path.join(root, "missing")])).toBeUndefined();
  expect(findSystemLibstdcxx([])).toBeUndefined();
});

test("mesenProcessEnv prepends LD_PRELOAD without duplicates and does not mutate baseEnv", () => {
  const baseEnv = { LD_PRELOAD: "/existing.so", FOO: "bar" };
  const env = mesenProcessEnv(baseEnv, {
    libstdcxxPath: "/usr/lib/libstdc++.so.6",
  });
  expect(env).not.toBe(baseEnv);
  expect(env.LD_PRELOAD).toBe("/usr/lib/libstdc++.so.6:/existing.so");
  expect(env.FOO).toBe("bar");
  expect(baseEnv.LD_PRELOAD).toBe("/existing.so");

  // Already present -> left alone, no duplicate.
  expect(
    mesenProcessEnv(
      { LD_PRELOAD: "/usr/lib/libstdc++.so.6:/existing.so" },
      { libstdcxxPath: "/usr/lib/libstdc++.so.6" },
    ).LD_PRELOAD,
  ).toBe("/usr/lib/libstdc++.so.6:/existing.so");

  // No existing LD_PRELOAD -> just the libstdcxx path.
  expect(
    mesenProcessEnv({}, { libstdcxxPath: "/usr/lib/libstdc++.so.6" })
      .LD_PRELOAD,
  ).toBe("/usr/lib/libstdc++.so.6");
});

test("mesenProcessEnv: null disables preload, configHome sets XDG_CONFIG_HOME", () => {
  expect(
    mesenProcessEnv({ LD_PRELOAD: "/existing.so" }, { libstdcxxPath: null })
      .LD_PRELOAD,
  ).toBe("/existing.so");
  expect(
    mesenProcessEnv({}, { libstdcxxPath: null }).LD_PRELOAD,
  ).toBeUndefined();

  const env = mesenProcessEnv(
    {},
    { libstdcxxPath: null, configHome: "/tmp/private-profile" },
  );
  expect(env.XDG_CONFIG_HOME).toBe("/tmp/private-profile");
});

test("seedMesenConfig seeds settings.json with {} and never overwrites", () => {
  const configHome = makeTempDir();
  const dir = seedMesenConfig(configHome);
  expect(dir).toBe(Path.join(configHome, "Mesen2"));
  const settingsPath = Path.join(dir, "settings.json");
  expect(fs.readFileSync(settingsPath, "utf8")).toBe("{}");

  fs.writeFileSync(settingsPath, '{"existing":true}');
  expect(seedMesenConfig(configHome)).toBe(dir);
  expect(fs.readFileSync(settingsPath, "utf8")).toBe('{"existing":true}');
});

test("mesenNativeLibs returns only the existing native libs, in order", () => {
  const configHome = makeTempDir();
  expect(mesenNativeLibs(configHome)).toEqual([]);

  const dir = Path.join(configHome, "Mesen2");
  fs.mkdirSync(dir, { recursive: true });
  fs.writeFileSync(Path.join(dir, "libHarfBuzzSharp.so"), "fake\n");
  fs.writeFileSync(Path.join(dir, "MesenCore.so"), "fake\n");

  expect(mesenNativeLibs(configHome)).toEqual([
    Path.join(dir, "MesenCore.so"),
    Path.join(dir, "libHarfBuzzSharp.so"),
  ]);
});

test("findMissingSharedLibs unions multiple paths, sorted and unique", async () => {
  const outputs: Record<string, string> = {
    "/fake/Mesen": "\tlibz.so.1 => not found\n\tlibaaa.so.1 => not found\n",
    "/fake/MesenCore.so":
      "\tlibz.so.1 => not found\n\tlibSDL2-2.0.so.0 => not found\n",
  };
  const runner = async (binPath: string) => outputs[binPath];

  await expect(
    findMissingSharedLibs(["/fake/Mesen", "/fake/MesenCore.so"], runner),
  ).resolves.toEqual(["libSDL2-2.0.so.0", "libaaa.so.1", "libz.so.1"]);
});
