import { execFile } from "child_process";
import crypto from "crypto";
import fs from "fs";
import os from "os";
import Path from "path";
import AdmZip from "adm-zip";
import release from "./mesenRelease.json";

type MesenReleaseData = {
  version: string;
  url: string;
  zipSha256: string;
  binaryName: string;
  binarySha256: string;
};

export const MESEN_RELEASE: MesenReleaseData = release as MesenReleaseData;

export type MesenSource = "setting" | "path" | "download";

/**
 * Directory where a downloaded Mesen lives: `<appDataDir>/mesen/<version>`.
 */
export const mesenDownloadDir = (appDataDir: string): string =>
  Path.join(appDataDir, "mesen", MESEN_RELEASE.version);

const isExecutableFile = (candidate: string): boolean => {
  try {
    if (!fs.statSync(candidate).isFile()) {
      return false;
    }
  } catch {
    return false;
  }
  try {
    fs.accessSync(candidate, fs.constants.X_OK);
    return true;
  } catch {
    return false;
  }
};

/**
 * Resolve the Mesen binary.
 *
 * Order: a non-blank setting (resolved to an absolute path and returned even
 * if the file does not exist, so the caller can report it), then the first
 * executable regular file named `Mesen` (then `mesen`) in the PATH-style
 * string `pathEnv`, then `<mesenDownloadDir>/Mesen` if it exists. Otherwise
 * undefined.
 */
export const resolveMesenPath = (opts: {
  setting?: string;
  pathEnv?: string;
  appDataDir: string;
}): { path: string; source: MesenSource } | undefined => {
  const setting = opts.setting?.trim();
  if (setting) {
    return { path: Path.resolve(setting), source: "setting" };
  }

  if (opts.pathEnv) {
    const dirs = opts.pathEnv
      .split(Path.delimiter)
      .filter((dir) => dir.trim().length > 0);
    for (const name of [MESEN_RELEASE.binaryName, "mesen"]) {
      for (const dir of dirs) {
        const candidate = Path.join(dir, name);
        if (isExecutableFile(candidate)) {
          return { path: candidate, source: "path" };
        }
      }
    }
  }

  const downloaded = Path.join(
    mesenDownloadDir(opts.appDataDir),
    MESEN_RELEASE.binaryName,
  );
  try {
    if (fs.statSync(downloaded).isFile()) {
      return { path: downloaded, source: "download" };
    }
  } catch {
    // Not downloaded yet.
  }

  return undefined;
};

export type MesenVersionCheck = {
  path: string;
  status: "ok" | "warn" | "error";
  version?: string;
  message: string;
};

const sha256OfFile = (filePath: string): string =>
  crypto.createHash("sha256").update(fs.readFileSync(filePath)).digest("hex");

/**
 * Check a Mesen binary against the tested build by comparing the SHA-256 of
 * the file with `MESEN_RELEASE.binarySha256` (no execution needed).
 */
export const checkMesenVersion = (
  binPath: string,
  expectedSha256: string = MESEN_RELEASE.binarySha256,
): MesenVersionCheck => {
  let stat: fs.Stats;
  try {
    stat = fs.statSync(binPath);
  } catch {
    return {
      path: binPath,
      status: "error",
      message: `Mesen binary not found: ${binPath}`,
    };
  }
  if (!stat.isFile()) {
    return {
      path: binPath,
      status: "error",
      message: `Mesen binary is not a regular file: ${binPath}`,
    };
  }
  try {
    fs.accessSync(binPath, fs.constants.X_OK);
  } catch {
    return {
      path: binPath,
      status: "error",
      message: `Mesen binary is not executable: ${binPath}`,
    };
  }

  const actual = sha256OfFile(binPath);
  if (actual === expectedSha256) {
    return {
      path: binPath,
      status: "ok",
      version: MESEN_RELEASE.version,
      message: `Mesen ${MESEN_RELEASE.version} (hash matches the tested build)`,
    };
  }
  return {
    path: binPath,
    status: "warn",
    message: `Unrecognised Mesen build at ${binPath}, tested ${MESEN_RELEASE.version}`,
  };
};

/**
 * Launch argv for Play. `--fullscreen` is Mesen2's command-line switch
 * (CommandLineHelper.cs at tag 2.1.1, case "fullscreen").
 */
export const mesenLaunchCommand = (
  mesenPath: string,
  romPath: string,
  opts?: { fullscreen?: boolean },
): { command: string; args: string[] } => ({
  command: mesenPath,
  args: [...(opts?.fullscreen ? ["--fullscreen"] : []), romPath],
});

/** Headless smoke argv (`--testRunner` needs no display). */
export const mesenTestRunnerCommand = (
  mesenPath: string,
  scriptPath: string,
  romPath: string,
  timeoutSeconds: number,
): { command: string; args: string[] } => ({
  command: mesenPath,
  args: [
    "--testRunner",
    `--timeout=${timeoutSeconds}`,
    "--enableStdout",
    scriptPath,
    romPath,
  ],
});

/**
 * Verify then extract a Mesen zip.
 *
 * The zip is hashed first; on mismatch an error naming the expected and
 * actual hashes is thrown and nothing is written (destDir is neither created
 * nor modified). On match the zip is extracted into a fresh temp dir beside
 * destDir, the `binaryName` entry is checked and made executable, and the
 * temp dir is renamed into place as destDir (replacing an older destDir).
 * Returns the binary path.
 */
export const installMesenZip = async (opts: {
  zipPath: string;
  destDir: string;
  expectedSha256?: string;
  binaryName?: string;
}): Promise<string> => {
  const expectedSha256 = opts.expectedSha256 ?? MESEN_RELEASE.zipSha256;
  const binaryName = opts.binaryName ?? MESEN_RELEASE.binaryName;

  const actualSha256 = sha256OfFile(opts.zipPath);
  if (actualSha256 !== expectedSha256) {
    throw new Error(
      `SHA-256 mismatch for ${opts.zipPath}: expected ${expectedSha256}, actual ${actualSha256}`,
    );
  }

  const destDir = opts.destDir;
  const parentDir = Path.dirname(destDir);
  fs.mkdirSync(parentDir, { recursive: true });
  const tempDir = fs.mkdtempSync(Path.join(parentDir, ".mesen-install-"));

  try {
    new AdmZip(opts.zipPath).extractAllTo(tempDir, true);
    const binaryPath = Path.join(tempDir, binaryName);
    let isFile = false;
    try {
      isFile = fs.statSync(binaryPath).isFile();
    } catch {
      isFile = false;
    }
    if (!isFile) {
      throw new Error(
        `Mesen zip does not contain ${binaryName}: ${opts.zipPath}`,
      );
    }
    fs.chmodSync(binaryPath, 0o755);
    fs.rmSync(destDir, { recursive: true, force: true });
    fs.renameSync(tempDir, destDir);
    return Path.join(destDir, binaryName);
  } catch (error) {
    fs.rmSync(tempDir, { recursive: true, force: true });
    throw error;
  }
};

/**
 * Download Mesen (from `MESEN_RELEASE.url` unless overridden) to a temp file,
 * install it into `mesenDownloadDir(appDataDir)`, and remove the temp file in
 * all cases. Returns the binary path.
 */
export const downloadMesen = async (opts: {
  appDataDir: string;
  url?: string;
  expectedSha256?: string;
  fetchImpl?: typeof fetch;
}): Promise<string> => {
  const url = opts.url ?? MESEN_RELEASE.url;
  const fetchImpl = opts.fetchImpl ?? fetch;
  const tempDir = fs.mkdtempSync(Path.join(os.tmpdir(), "mesen-download-"));
  const zipPath = Path.join(tempDir, "Mesen.zip");

  try {
    const response = await fetchImpl(url);
    if (!response.ok) {
      throw new Error(
        `Failed to download Mesen from ${url}: HTTP ${response.status}`,
      );
    }
    fs.writeFileSync(zipPath, Buffer.from(await response.arrayBuffer()));
    return await installMesenZip({
      zipPath,
      destDir: mesenDownloadDir(opts.appDataDir),
      expectedSha256: opts.expectedSha256,
    });
  } finally {
    fs.rmSync(tempDir, { recursive: true, force: true });
  }
};

const runLdd = (binPath: string): Promise<string> =>
  new Promise((resolve, reject) => {
    execFile("ldd", [binPath], (error, stdout, stderr) => {
      if (error) {
        const output = `${stdout}${stderr}`.trim();
        reject(
          new Error(`ldd failed for ${binPath}${output ? `: ${output}` : ""}`),
        );
        return;
      }
      resolve(stdout);
    });
  });

const DEFAULT_LIBSTDCXX_CANDIDATES: readonly string[] = [
  "/usr/lib/libstdc++.so.6",
  "/usr/lib64/libstdc++.so.6",
  "/usr/lib/x86_64-linux-gnu/libstdc++.so.6",
  "/lib/x86_64-linux-gnu/libstdc++.so.6",
];

/**
 * Find the system libstdc++ shared library: the first existing regular file
 * among `candidates` (defaults to the usual Linux locations). Undefined if
 * none exists.
 */
export const findSystemLibstdcxx = (
  candidates: readonly string[] = DEFAULT_LIBSTDCXX_CANDIDATES,
): string | undefined => {
  for (const candidate of candidates) {
    try {
      if (fs.statSync(candidate).isFile()) {
        return candidate;
      }
    } catch {
      // Try the next candidate.
    }
  }
  return undefined;
};

/**
 * Environment for running Mesen as a child process.
 *
 * Mesen 2.1.1 aborts on newer Linux distros (std::bad_cast in MesenCore's
 * statically linked libstdc++); preloading the system libstdc++ via
 * LD_PRELOAD fixes it, so on Linux the found system libstdc++ is prepended
 * to any existing LD_PRELOAD (no duplicate if already present). Pass
 * `libstdcxxPath: null` to disable. When `configHome` is set,
 * XDG_CONFIG_HOME is pointed at it so Mesen uses that profile.
 */
export const mesenProcessEnv = (
  baseEnv: NodeJS.ProcessEnv,
  opts?: { libstdcxxPath?: string | null; configHome?: string },
): NodeJS.ProcessEnv => {
  const env: NodeJS.ProcessEnv = { ...baseEnv };

  const libstdcxxPath =
    opts?.libstdcxxPath === undefined
      ? process.platform === "linux"
        ? findSystemLibstdcxx()
        : undefined
      : opts.libstdcxxPath;

  if (libstdcxxPath) {
    const existing = env.LD_PRELOAD;
    const entries = existing ? existing.split(":").filter(Boolean) : [];
    if (!entries.includes(libstdcxxPath)) {
      env.LD_PRELOAD = [libstdcxxPath, ...entries].join(":");
    }
  }

  if (opts?.configHome) {
    env.XDG_CONFIG_HOME = opts.configHome;
  }

  return env;
};

/** Directory Mesen uses for its config under a config home. */
const mesenConfigDir = (configHome: string): string =>
  Path.join(configHome, "Mesen2");

/**
 * Seed `<configHome>/Mesen2/settings.json` with `{}` if it does not exist, so
 * `--testRunner` skips Mesen's first-run wizard (which otherwise runs before
 * the test-runner check). Returns the Mesen2 dir.
 */
export const seedMesenConfig = (configHome: string): string => {
  const dir = mesenConfigDir(configHome);
  fs.mkdirSync(dir, { recursive: true });
  const settingsPath = Path.join(dir, "settings.json");
  if (!fs.existsSync(settingsPath)) {
    fs.writeFileSync(settingsPath, "{}");
  }
  return dir;
};

const MESEN_NATIVE_LIB_NAMES: readonly string[] = [
  "MesenCore.so",
  "libSkiaSharp.so",
  "libHarfBuzzSharp.so",
];

/**
 * The native libraries Mesen extracts into its config dir and actually runs
 * code from: those under `<configHome>/Mesen2` that exist. `ldd` on the
 * outer Mesen ELF cannot see these, so check them explicitly.
 */
export const mesenNativeLibs = (configHome: string): string[] => {
  const dir = mesenConfigDir(configHome);
  const libs: string[] = [];
  for (const name of MESEN_NATIVE_LIB_NAMES) {
    const libPath = Path.join(dir, name);
    try {
      if (fs.statSync(libPath).isFile()) {
        libs.push(libPath);
      }
    } catch {
      // Not extracted yet.
    }
  }
  return libs;
};

/**
 * Run `ldd` on each path and return the sorted, unique library names found
 * on `=> not found` lines. An error from ldd itself (e.g. not a dynamic
 * executable) throws with ldd's output.
 */
export const findMissingSharedLibs = async (
  binPaths: string | readonly string[],
  runLddImpl: (binPath: string) => Promise<string> = runLdd,
): Promise<string[]> => {
  const paths = typeof binPaths === "string" ? [binPaths] : binPaths;
  const missing = new Set<string>();

  for (const binPath of paths) {
    let output: string;
    try {
      output = await runLddImpl(binPath);
    } catch (error) {
      if (error instanceof Error) {
        throw error;
      }
      throw new Error(String(error));
    }
    for (const line of output.split(/\r?\n/)) {
      const match = /^\s*(\S+)\s+=>\s+not found\b/.exec(line);
      if (match) {
        missing.add(match[1]);
      }
    }
  }

  return [...missing].sort();
};
