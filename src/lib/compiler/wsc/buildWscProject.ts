import fs from "fs-extra";
import Path from "path";
import loadProject from "lib/project/loadProjectData";
import { decompressProjectResources } from "shared/lib/resources/compression";
import { buildRunner } from "lib/compiler/buildRunner";
import { loadEngineSchema } from "lib/project/loadEngineSchema";
import { getROMFilename } from "shared/lib/helpers/filePaths";
import { framesPerSecondForScreenMode } from "shared/lib/compiler/frames";
import { buildWsc, checkWscPrerequisites } from "./buildWsc";

/**
 * Build a GB Studio project into a WSC ROM: exactly the CLI's `make:wsc`
 * path (prerequisite check, load, export via buildRunner, product build via
 * buildWsc). Returns the destination ROM, its size, and the linked ELF in
 * the build state tree (`<stateDir>/build/product.elf`).
 *
 * `progress`/`warnings` receive prerequisite and buildWsc output;
 * `exportProgress`/`exportWarnings` receive the export (buildRunner)
 * output, defaulting to `progress`/`warnings`. The CLI passes
 * verbose-gated callbacks for the export, as it did before this shared
 * build existed.
 */
export const buildWscProject = async (opts: {
  projectFile: string;
  destination: string;
  toolchainRoot: string;
  tmpPath: string;
  stateDir?: string;
  framesPerSecond?: number;
  screenMode?: "full" | "gb";
  progress: (message: string) => void;
  warnings: (message: string) => void;
  exportProgress?: (message: string) => void;
  exportWarnings?: (message: string) => void;
}): Promise<{ romPath: string; size: number; elfPath: string }> => {
  const {
    projectFile,
    destination,
    toolchainRoot,
    tmpPath,
    progress,
    warnings,
    exportProgress = progress,
    exportWarnings = warnings,
  } = opts;

  checkWscPrerequisites(toolchainRoot, warnings);

  const projectRoot = Path.resolve(Path.dirname(projectFile));
  const loadedProject = await loadProject(projectFile);
  const project = decompressProjectResources(loadedProject.resources);

  // An explicit screen mode overrides the project setting for this build.
  const screenMode = opts.screenMode ?? project.settings.screenMode;
  project.settings.screenMode = screenMode;

  // --fps always wins; otherwise the screen mode sets the default.
  const fps = opts.framesPerSecond ?? framesPerSecondForScreenMode(screenMode);
  if (!Number.isFinite(fps) || fps <= 0) {
    throw new Error(`invalid frames per second: ${fps}`);
  }

  const engineSchema = await loadEngineSchema(projectRoot);

  const tmpBuildDir = Path.join(tmpPath, "_gbsbuild");

  const colorOnly = project.settings.colorMode === "color";
  const romFilename = getROMFilename(
    project.settings.romFilename,
    project.metadata.name,
    colorOnly,
    "rom",
  );

  const { result } = buildRunner({
    project,
    buildType: "rom",
    projectRoot,
    engineSchema,
    tmpPath,
    outputRoot: tmpBuildDir,
    romFilename,
    debugEnabled: false,
    wsc: true, // every build in this fork targets the WSC
    framesPerSecond: fps,
    make: false,
    progress: exportProgress,
    warnings: exportWarnings,
  });

  const buildResult = await result;
  if (buildResult.status === "cancelled") {
    throw new Error("BUILD_CANCELLED");
  }
  if (buildResult.status === "failed") {
    throw new Error(buildResult.error);
  }

  const { romPath, size, elfPath } = await buildWsc({
    exportDir: tmpBuildDir,
    projectRoot,
    projectFile,
    destination,
    toolchainRoot,
    stateDir: opts.stateDir || process.env.WSC_PRODUCT_STATE,
    progress,
    warnings,
  });

  if (!(await fs.pathExists(elfPath))) {
    throw new Error(`WSC build did not produce ${elfPath}`);
  }

  return { romPath, size, elfPath };
};
