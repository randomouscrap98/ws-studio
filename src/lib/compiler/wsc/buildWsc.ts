import crypto from "crypto";
import fs from "fs-extra";
import os from "os";
import Path from "path";
import { spawnSync } from "child_process";
import spawn, { ChildProcess } from "lib/helpers/cli/spawn";
import { killProcessTree } from "lib/helpers/cli/killProcessTree";
import { main as runS2C } from "./s2c";
import { convert as convertD2C } from "./d2c";
import { checkToolchain } from "./toolchain";
import { warnWscIgnoresEjectedEngine } from "lib/compiler/ejectedEngineWarning";

const CONVERTER_STATES = "topdown,platform,shmup,pointnclick,adventure";
const S2C_NAME = "product";

const fail = (message: string): never => {
  throw new Error(message);
};

/**
 * The ws-studio source tree root, i.e. the directory holding
 * `wsc/product/Makefile`. Every `wsc/` lookup goes through here so that
 * packaging `wsc/` into the app later changes one place.
 */
export const resolveWscRoot = (start: string = __dirname): string => {
  if (typeof process.resourcesPath === "string") {
    const resourcesRoot = Path.resolve(process.resourcesPath);
    if (fs.existsSync(Path.join(resourcesRoot, "wsc", "product", "Makefile"))) {
      return resourcesRoot;
    }
  }
  let dir = Path.resolve(start);
  for (;;) {
    if (fs.existsSync(Path.join(dir, "wsc", "product", "Makefile"))) {
      return dir;
    }
    const parent = Path.dirname(dir);
    if (parent === dir) {
      return fail(
        "cannot find wsc/product/Makefile; WonderSwan builds need the " +
          "ws-studio source tree",
      );
    }
    dir = parent;
  }
};

const sanitize = (name: string): string =>
  name.replace(/[^A-Za-z0-9_.-]+/g, "_") || "project";

/** fs.copy filter: skip Python bytecode caches in the copied build tree. */
const copyFilter = (src: string): boolean =>
  !src.split(Path.sep).includes("__pycache__");

/** Script inputs in the same sorted order as the product Makefile. */
const findScripts = (root: string): string[] => {
  const files: string[] = [];
  const walk = (dir: string): void => {
    for (const entry of fs.readdirSync(dir, { withFileTypes: true })) {
      const full = Path.join(dir, entry.name);
      if (entry.isDirectory()) walk(full);
      else if (entry.name.endsWith(".s")) files.push(full);
    }
  };
  walk(root);
  return files.sort();
};

/**
 * Check the Wonderful install and `make` before an expensive export.
 * Throws on errors; reports version warnings through `warnings`.
 */
export const checkWscPrerequisites = (
  toolchainRoot: string,
  warnings: (message: string) => void,
): void => {
  const check = checkToolchain(toolchainRoot);
  if (check.status === "error") {
    fail(check.messages.join("\n"));
  }
  for (const message of check.messages) {
    warnings(`WonderSwan toolchain: ${message}`);
  }
  const make = spawnSync("make", ["--version"], { stdio: "ignore" });
  if (make.error || make.status !== 0) {
    fail("make is required for WonderSwan builds but was not found in PATH");
  }
};

export type WscBuildOptions = {
  /** Ejected GBDK/GBVM project produced by compileData + ejectBuild. */
  exportDir: string;
  /** Directory containing the project's .gbsproj file. */
  projectRoot: string;
  /** The .gbsproj file, used only for a stable build directory name. */
  projectFile: string;
  /** Destination .wsc path. */
  destination: string;
  /** Wonderful install root (see toolchain.ts resolveToolchainRoot). */
  toolchainRoot: string;
  /** Build state directory; defaults to a per-project dir under wsc/build. */
  stateDir?: string;
  progress: (message: string) => void;
  warnings: (message: string) => void;
};

const children = new Set<ChildProcess>();

/** Kill a running WSC `make` and its compiler processes. */
export const cancelWscBuild = async (): Promise<void> => {
  await Promise.all([...children].map(killProcessTree));
};

/**
 * Build an exported project into a WSC ROM with the shared engine makefile.
 * Callers run checkWscPrerequisites first (before the export).
 */
export const buildWsc = async ({
  exportDir,
  projectRoot,
  projectFile,
  destination,
  toolchainRoot,
  stateDir: stateDirOption,
  progress,
  warnings,
}: WscBuildOptions): Promise<{
  romPath: string;
  size: number;
  elfPath: string;
}> => {
  const repoRoot = resolveWscRoot();
  warnWscIgnoresEjectedEngine(projectRoot, warnings);

  if (!fs.existsSync(Path.join(exportDir, "src", "data"))) {
    return fail(
      `export did not produce ${Path.join(exportDir, "src", "data")}`,
    );
  }

  const digest = crypto
    .createHash("sha1")
    .update(Path.resolve(projectFile))
    .digest("hex")
    .slice(0, 8);
  // Default state lives under the OS temp dir, not the source tree: in the
  // packaged app the resources path contains a space ("GB Studio-..."),
  // which splits make prerequisites derived from stateDir, and it may be
  // read-only. ROM bytes are verified path-independent.
  const stateDir = Path.resolve(
    stateDirOption ||
      Path.join(
        os.tmpdir(),
        "gb-studio-wsc",
        `${sanitize(Path.basename(projectRoot))}-${digest}`,
      ),
  );
  const buildDir = Path.join(stateDir, "build");
  const genDir = Path.join(stateDir, "gen");
  const s2cDir = Path.join(genDir, "s2c");
  const s2cHeader = Path.join(s2cDir, `${S2C_NAME}.h`);
  const s2cSource = Path.join(s2cDir, `${S2C_NAME}.c`);
  const romPath = Path.join(stateDir, "product.wsc");
  await fs.ensureDir(stateDir);

  // Copy a loose build tree into the state dir and run make there: in the
  // packaged app the source paths contain a space ("GB Studio-...") and
  // appData lives inside app.asar — make and gcc need real, unspaced
  // files. fs.copy reads through the asar transparently under Electron.
  const treeRoot = Path.join(stateDir, "tree");
  await fs.remove(treeRoot);
  for (const entry of [
    "product",
    "engine.mk",
    "include",
    "src",
    "tools",
    "host",
    "toolchain",
  ]) {
    await fs.copy(
      Path.join(repoRoot, "wsc", entry),
      Path.join(treeRoot, "wsc", entry),
      {
        filter: copyFilter,
      },
    );
  }
  await fs.copy(
    Path.join(repoRoot, "appData", "engine", "gbvm"),
    Path.join(treeRoot, "appData", "engine", "gbvm"),
    { filter: copyFilter },
  );
  // The converter .ts files are never read in prebuilt mode, but make
  // still walks them as prerequisites: every engine object depends on
  // $(D2C_STAMP) (engine.mk), whose deps include
  // $(ROOT_DIR)/src/lib/compiler/wsc/{d2c,s2c}.ts. Copy the directory so
  // those paths exist under the tree root.
  await fs.copy(
    Path.join(repoRoot, "src", "lib", "compiler", "wsc"),
    Path.join(treeRoot, "src", "lib", "compiler", "wsc"),
    { filter: copyFilter },
  );
  const productDir = Path.join(treeRoot, "wsc", "product");

  // Run the converters in-process; the make step only compiles their output.
  const scripts = findScripts(Path.join(exportDir, "src", "data"));
  const s2cStatus = runS2C([
    "--include",
    Path.join(exportDir, "include"),
    "--out",
    s2cDir,
    "--name",
    S2C_NAME,
    ...scripts,
  ]);
  if (s2cStatus !== 0) {
    return fail(`WSC script conversion failed (s2c exit ${s2cStatus})`);
  }
  await fs.remove(Path.join(genDir, "data"));
  await fs.remove(Path.join(genDir, "include"));
  try {
    const converted = convertD2C(
      exportDir,
      genDir,
      s2cHeader,
      s2cSource,
      CONVERTER_STATES,
    );
    progress(
      `d2c: ${converted.scenes} scenes, ${converted.scripts} scripts, ` +
        `${converted.stubs} RAM stubs`,
    );
  } catch (error) {
    return fail(
      `WSC data conversion failed: ${
        error instanceof Error ? error.message : String(error)
      }`,
    );
  }
  await fs.writeFile(Path.join(genDir, "d2c.stamp"), "");

  // The engine compiles with ~100 known -Wall warnings, so compiler stderr
  // goes to the plain log; on failure its tail is repeated in the error.
  const stderrTail: string[] = [];
  const { child, completed } = spawn(
    "make",
    [
      "-C",
      productDir,
      `EXPORT_DIR=${exportDir}`,
      `PROJECT_DIR=${projectRoot}`,
      `BUILDDIR=${buildDir}`,
      `GEN_DIR=${genDir}`,
      `ROM=${romPath}`,
      "CONVERTERS=prebuilt",
      "all",
    ],
    { env: { ...process.env, WONDERFUL_TOOLCHAIN: toolchainRoot } },
    {
      onLog: progress,
      onError: (line) => {
        progress(line);
        stderrTail.push(line);
        if (stderrTail.length > 20) {
          stderrTail.shift();
        }
      },
    },
  );
  children.add(child);
  try {
    await completed;
  } catch (status) {
    return fail(
      [
        typeof status === "number"
          ? `WSC build failed (make exited with status ${status})`
          : "WSC build failed: cannot run make",
        ...stderrTail,
      ].join("\n"),
    );
  } finally {
    children.delete(child);
  }
  if (!fs.existsSync(romPath)) {
    return fail(`WSC build did not produce ${romPath}`);
  }
  const { size } = await fs.stat(romPath);
  if (size === 0) {
    return fail(`WSC build produced an empty ROM at ${romPath}`);
  }
  await fs.ensureDir(Path.dirname(Path.resolve(destination)));
  await fs.copy(romPath, destination);
  progress(
    `WSC ROM written to ${destination} (${size} bytes, build ${romPath})`,
  );
  return {
    romPath: destination,
    size,
    elfPath: Path.join(buildDir, "product.elf"),
  };
};
