import { execFile, spawn } from "child_process";
import fs from "fs";
import os from "os";
import Path from "path";
import { buildWscProject } from "./buildWscProject";
import { resolveWscRoot } from "./buildWsc";
import { checkToolchain } from "./toolchain";
import {
  checkMesenVersion,
  findMissingSharedLibs,
  mesenNativeLibs,
  mesenProcessEnv,
  mesenTestRunnerCommand,
  resolveMesenPath,
  seedMesenConfig,
} from "./mesen";

export type DoctorStatus = "ok" | "warn" | "error" | "skipped";

export type DoctorCheck = {
  id: "toolchain" | "mesen" | "mesen-libs" | "build" | "smoke";
  label: string;
  status: DoctorStatus;
  message: string;
  details?: string[];
};

export type DoctorReport = {
  status: "ok" | "warn" | "error";
  checks: DoctorCheck[];
};

/**
 * Default app-data directory on Linux, matching Electron's userData:
 * `$XDG_CONFIG_HOME/GB Studio` or `~/.config/GB Studio`.
 */
export const defaultAppDataDir = (): string =>
  Path.join(
    process.env.XDG_CONFIG_HOME || Path.join(os.homedir(), ".config"),
    "GB Studio",
  );

/**
 * Lua script for Mesen's `--testRunner`: proves the engine itself runs by
 * requiring the engine frame counter (`sys_time`, a 16-bit little-endian
 * value in WonderSwan IRAM at the given CPU address) to advance by at least
 * 30 between frame 30 and frame 90. Exits 42 on success, 1 otherwise.
 *
 * Memory type: `emu.memType.wsMemory` is Mesen2's WonderSwan CPU address
 * space (20-bit physical, see Core/Shared/MemoryType.h `WsMemory` and
 * MemoryDumper's 0x100000 size); the ELF symbol value masked to 16 bits is
 * the IRAM offset within it. Verified empirically: on a product ROM this
 * reads an advancing counter, while `wsPrgRom` at the same address does not.
 */
export const smokeLuaScript = (sysTimeAddress: number): string => {
  const address = sysTimeAddress & 0xffff;
  return [
    `local addr = 0x${address.toString(16)}`,
    "local frames = 0",
    "local first = nil",
    "local function readSysTime()",
    "  local lo = emu.read(addr, emu.memType.wsMemory) or 0",
    "  local hi = emu.read(addr + 1, emu.memType.wsMemory) or 0",
    "  return lo + hi * 256",
    "end",
    "emu.addEventCallback(function()",
    "  frames = frames + 1",
    "  if frames == 30 then",
    "    first = readSysTime()",
    '    print("sys_time at frame 30: " .. first)',
    "  elseif frames == 90 then",
    "    local second = readSysTime()",
    '    print("sys_time at frame 90: " .. second)',
    "    if first ~= nil and second - first >= 30 then",
    "      emu.stop(42)",
    "    else",
    "      emu.stop(1)",
    "    end",
    "  elseif frames > 300 then",
    "    emu.stop(1)",
    "  end",
    "end, emu.eventType.endFrame)",
    "",
  ].join("\n");
};

/** Read the `sys_time` symbol address (ELF value & 0xFFFF) from the linked ELF. */
const sysTimeAddress = (
  elfPath: string,
  toolchainRoot: string,
): Promise<number> => {
  const nm = Path.join(
    toolchainRoot,
    "toolchain",
    "gcc-ia16-elf",
    "bin",
    "ia16-elf-nm",
  );
  const { promise, resolve, reject } = Promise.withResolvers<number>();
  execFile(
    nm,
    [elfPath],
    { encoding: "utf8", maxBuffer: 4 * 1024 * 1024 },
    (error, stdout, stderr) => {
      if (error) {
        const output = `${stdout}${stderr}`.trim();
        reject(
          new Error(
            `ia16-elf-nm failed for ${elfPath}${output ? `: ${output}` : ""}: ${error.message}`,
          ),
        );
        return;
      }
      for (const line of stdout.split(/\r?\n/)) {
        const fields = line.trim().split(/\s+/);
        if (fields.length >= 3 && fields[fields.length - 1] === "sys_time") {
          const value = Number.parseInt(fields[0], 16);
          if (Number.isFinite(value)) {
            resolve(value & 0xffff);
            return;
          }
        }
      }
      reject(new Error(`no sys_time symbol in ${elfPath}`));
    },
  );
  return promise;
};

type MesenRunResult = {
  status: number | null;
  signal: NodeJS.Signals | null;
  stdout: string;
  stderr: string;
  error?: Error;
};

/**
 * Run Mesen's `--testRunner` without blocking the event loop (runDoctor is
 * called from Electron's main process). Mesen's own `--timeout` should end
 * the run; if it does not, SIGTERM at timeoutSeconds + 15s grace, then
 * SIGKILL 5s later. Resolves on close/error with captured output (capped)
 * instead of rejecting, mirroring a sync spawn result.
 */
const runMesenTestRunner = (
  command: string,
  args: string[],
  env: NodeJS.ProcessEnv,
  timeoutSeconds: number,
): Promise<MesenRunResult> => {
  const { promise, resolve } = Promise.withResolvers<MesenRunResult>();
  const child = spawn(command, args, { env });
  let stdout = "";
  let stderr = "";
  let settled = false;
  let spawnError: Error | undefined;

  const cap = 10 * 1024 * 1024;
  child.stdout?.setEncoding("utf8");
  child.stdout?.on("data", (chunk: string) => {
    stdout = (stdout + chunk).slice(-cap);
  });
  child.stderr?.setEncoding("utf8");
  child.stderr?.on("data", (chunk: string) => {
    stderr = (stderr + chunk).slice(-cap);
  });

  const termTimer = setTimeout(
    () => {
      child.kill("SIGTERM");
    },
    timeoutSeconds * 1000 + 15000,
  );
  const killTimer = setTimeout(
    () => {
      child.kill("SIGKILL");
    },
    timeoutSeconds * 1000 + 20000,
  );

  const finish = (status: number | null, signal: NodeJS.Signals | null) => {
    if (settled) {
      return;
    }
    settled = true;
    clearTimeout(termTimer);
    clearTimeout(killTimer);
    resolve({ status, signal, stdout, stderr, error: spawnError });
  };

  child.on("error", (error) => {
    spawnError = error;
    finish(null, null);
  });
  child.on("close", (code, signal) => {
    finish(code, signal);
  });
  return promise;
};

const lastLines = (text: string, count: number): string[] =>
  text
    .split(/\r?\n/)
    .filter((line) => line.trim().length > 0)
    .slice(-count);

/**
 * Run a built ROM headlessly in Mesen and check the engine frame counter
 * advances (see smokeLuaScript). Exit 42 is success; anything else — a
 * different exit code, a signal, or a runner timeout — is an error carrying
 * the last lines of Mesen's output. Missing shared libraries in the native
 * libs Mesen extracts on first run are also reported here.
 */
export const runMesenSmoke = async (opts: {
  mesenPath: string;
  romPath: string;
  elfPath: string;
  toolchainRoot: string;
  configHome: string;
  timeoutSeconds?: number;
}): Promise<DoctorCheck> => {
  const id = "smoke" as const;
  const label = "Mesen smoke test";
  const timeoutSeconds = opts.timeoutSeconds ?? 30;

  let address: number;
  try {
    address = await sysTimeAddress(opts.elfPath, opts.toolchainRoot);
  } catch (error) {
    return {
      id,
      label,
      status: "error",
      message: `could not read sys_time from ${opts.elfPath}`,
      details: [error instanceof Error ? error.message : String(error)],
    };
  }

  seedMesenConfig(opts.configHome);
  const env = mesenProcessEnv(process.env, { configHome: opts.configHome });

  const scriptDir = fs.mkdtempSync(Path.join(os.tmpdir(), "mesen-smoke-"));
  const scriptPath = Path.join(scriptDir, "smoke.lua");
  fs.writeFileSync(scriptPath, smokeLuaScript(address));

  const { command, args } = mesenTestRunnerCommand(
    opts.mesenPath,
    scriptPath,
    opts.romPath,
    timeoutSeconds,
  );

  let run: MesenRunResult;
  try {
    run = await runMesenTestRunner(command, args, env, timeoutSeconds);
  } finally {
    fs.rmSync(scriptDir, { recursive: true, force: true });
  }

  const stdout = run.stdout;
  const stderr = run.stderr;
  const outputLines = lastLines(`${stdout}\n${stderr}`, 10);

  const missingNativeLibs: string[] = [];
  let nativeLibError: string | undefined;
  try {
    missingNativeLibs.push(
      ...(await findMissingSharedLibs(mesenNativeLibs(opts.configHome))),
    );
  } catch (error) {
    nativeLibError = error instanceof Error ? error.message : String(error);
  }

  if (run.error) {
    return {
      id,
      label,
      status: "error",
      message: `Mesen smoke test failed to run: ${run.error.message}`,
      details: outputLines,
    };
  }

  const sysTimeLines = outputLines.filter((line) => line.includes("sys_time"));

  if (run.status !== 42) {
    const cause =
      run.status === null
        ? `terminated by signal ${run.signal ?? "unknown"}`
        : `exit code ${run.status}`;
    const details = [...outputLines];
    if (missingNativeLibs.length > 0) {
      details.push(`missing shared libraries: ${missingNativeLibs.join(", ")}`);
    }
    if (nativeLibError) {
      details.push(nativeLibError);
    }
    return {
      id,
      label,
      status: "error",
      message: `Mesen smoke test failed (${cause})`,
      details,
    };
  }

  if (missingNativeLibs.length > 0) {
    return {
      id,
      label,
      status: "error",
      message: `Mesen smoke test passed, but native libraries are missing shared libraries: ${missingNativeLibs.join(", ")}`,
      details: [...sysTimeLines, ...missingNativeLibs],
    };
  }
  if (nativeLibError) {
    return {
      id,
      label,
      status: "error",
      message: `Mesen smoke test passed, but checking its native libraries failed: ${nativeLibError}`,
      details: sysTimeLines,
    };
  }

  return {
    id,
    label,
    status: "ok",
    message:
      sysTimeLines.length > 0
        ? `engine frame counter advanced (${sysTimeLines.join("; ")})`
        : "engine frame counter advanced",
  };
};

/**
 * Run the full doctor check sequence: Wonderful toolchain, Mesen presence
 * and version, Mesen's shared libraries, a fixture-project build, and a
 * headless Mesen smoke test proving the built ROM's engine runs.
 */
export const runDoctor = async (opts: {
  toolchainRoot: string;
  mesenSetting?: string;
  pathEnv?: string;
  appDataDir: string;
  workDir: string;
  projectFile?: string;
  progress?: (message: string) => void;
}): Promise<DoctorReport> => {
  const checks: DoctorCheck[] = [];
  const progress = opts.progress ?? ((): void => undefined);

  // Toolchain
  const toolchain = checkToolchain(opts.toolchainRoot);
  checks.push({
    id: "toolchain",
    label: "Wonderful toolchain",
    status: toolchain.status,
    message:
      toolchain.messages.length > 0
        ? toolchain.messages[0]
        : `Wonderful toolchain at ${toolchain.root} matches the tested manifest`,
    details: toolchain.messages,
  });

  // Mesen
  const resolvedMesen = resolveMesenPath({
    setting: opts.mesenSetting,
    pathEnv: opts.pathEnv ?? process.env.PATH,
    appDataDir: opts.appDataDir,
  });
  let mesenPath: string | undefined;
  let mesenOk = false;
  if (!resolvedMesen) {
    checks.push({
      id: "mesen",
      label: "Mesen",
      status: "error",
      message:
        "Mesen not found: set the Mesen path in Preferences, put Mesen on " +
        "your PATH, or download it with `gb-studio-cli doctor --download-mesen`",
    });
  } else {
    mesenPath = resolvedMesen.path;
    const version = checkMesenVersion(resolvedMesen.path);
    mesenOk = version.status !== "error";
    checks.push({
      id: "mesen",
      label: "Mesen",
      status: version.status,
      message: version.message,
      details: [`${resolvedMesen.path} (${resolvedMesen.source})`],
    });
  }

  // Mesen shared libraries
  let mesenLibsOk = false;
  if (!mesenPath) {
    checks.push({
      id: "mesen-libs",
      label: "Mesen libraries",
      status: "skipped",
      message: "skipped because Mesen was not found",
    });
  } else {
    try {
      const missing = await findMissingSharedLibs(mesenPath);
      if (missing.length > 0) {
        checks.push({
          id: "mesen-libs",
          label: "Mesen libraries",
          status: "error",
          message: `missing shared libraries: ${missing.join(", ")}`,
          details: missing,
        });
      } else {
        mesenLibsOk = true;
        checks.push({
          id: "mesen-libs",
          label: "Mesen libraries",
          status: "ok",
          message: "all shared libraries found",
        });
      }
    } catch (error) {
      checks.push({
        id: "mesen-libs",
        label: "Mesen libraries",
        status: "error",
        message: error instanceof Error ? error.message : String(error),
        details: lastLines(
          error instanceof Error ? error.message : String(error),
          10,
        ),
      });
    }
  }

  // Fixture build
  let built: { romPath: string; size: number; elfPath: string } | undefined;
  if (toolchain.status === "error") {
    checks.push({
      id: "build",
      label: "Fixture build",
      status: "skipped",
      message: "skipped because the Wonderful toolchain check failed",
    });
  } else {
    const buildWarnings: string[] = [];
    try {
      fs.mkdirSync(opts.workDir, { recursive: true });
      const tmpPath = Path.join(opts.workDir, "tmp");
      fs.mkdirSync(tmpPath, { recursive: true });
      built = await buildWscProject({
        projectFile:
          opts.projectFile ??
          Path.join(
            resolveWscRoot(),
            "wsc",
            "doctor",
            "project",
            "project.gbsproj",
          ),
        destination: Path.join(opts.workDir, "doctor.wsc"),
        toolchainRoot: opts.toolchainRoot,
        tmpPath,
        stateDir: Path.join(opts.workDir, "state"),
        progress,
        warnings: (message) => buildWarnings.push(message),
        exportProgress: progress,
        exportWarnings: (message) => buildWarnings.push(message),
      });
      checks.push({
        id: "build",
        label: "Fixture build",
        status: "ok",
        message: `built ${built.romPath} (${built.size} bytes)`,
        details: buildWarnings,
      });
    } catch (error) {
      const message = error instanceof Error ? error.message : String(error);
      checks.push({
        id: "build",
        label: "Fixture build",
        status: "error",
        message: message.split("\n")[0],
        details: [...buildWarnings, ...message.split("\n").slice(1)],
      });
    }
  }

  // Smoke test
  if (!built) {
    checks.push({
      id: "smoke",
      label: "Mesen smoke test",
      status: "skipped",
      message: "skipped because the fixture build did not succeed",
    });
  } else if (!mesenPath || !mesenOk || !mesenLibsOk) {
    checks.push({
      id: "smoke",
      label: "Mesen smoke test",
      status: "skipped",
      message: "skipped because the Mesen checks failed",
    });
  } else {
    checks.push(
      await runMesenSmoke({
        mesenPath,
        romPath: built.romPath,
        elfPath: built.elfPath,
        toolchainRoot: opts.toolchainRoot,
        configHome: Path.join(opts.workDir, "mesen-config"),
      }),
    );
  }

  const rank: Record<DoctorStatus, number> = {
    ok: 0,
    warn: 1,
    error: 2,
    skipped: -1,
  };
  let status: DoctorReport["status"] = "ok";
  for (const check of checks) {
    if (check.status === "skipped") {
      continue;
    }
    if (rank[check.status] > rank[status]) {
      status = check.status as DoctorReport["status"];
    }
  }

  return { status, checks };
};

/** Human-readable doctor report: one line per check, details indented. */
export const formatDoctorReport = (report: DoctorReport): string => {
  const lines: string[] = [];
  for (const check of report.checks) {
    lines.push(`[${check.status}] ${check.label}: ${check.message}`);
    for (const detail of check.details ?? []) {
      lines.push(`  ${detail}`);
    }
  }
  lines.push(`Overall: ${report.status}`);
  return lines.join("\n");
};
