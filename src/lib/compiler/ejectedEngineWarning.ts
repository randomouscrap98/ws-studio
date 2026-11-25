import fs from "fs-extra";
import Path from "path";
import { defaultEngineMetaPath, defaultEngineRoot } from "consts";
import l10n from "shared/lib/lang/l10n";

/** Directories an ejected engine may contain that are not engine sources. */
const ignoredDirectories = new Set([".git", "obj", "build", "third-party"]);

type StockEngineRoots = {
  engineRoot?: string;
  engineMeta?: string;
};

const listFiles = (root: string, current = "", files: string[] = []) => {
  for (const entry of fs.readdirSync(Path.join(root, current), {
    withFileTypes: true,
  })) {
    const relative = current ? Path.join(current, entry.name) : entry.name;
    if (entry.isDirectory()) {
      if (!ignoredDirectories.has(entry.name)) {
        listFiles(root, relative, files);
      }
    } else if (entry.isFile()) {
      files.push(relative);
    }
  }
  return files;
};

const posix = (path: string) => path.split(Path.sep).join("/");

/** Ejected engine files that are absent from, or differ from, the stock engine. */
export const ejectedEngineDifferences = (
  ejectedRoot: string,
  stock: StockEngineRoots = {},
): string[] => {
  if (!fs.existsSync(ejectedRoot)) {
    return [];
  }
  const engineRoot = stock.engineRoot ?? defaultEngineRoot;
  const engineMeta = stock.engineMeta ?? defaultEngineMetaPath;
  const differences: string[] = [];
  for (const relative of listFiles(ejectedRoot)) {
    const ejected = Path.join(ejectedRoot, relative);
    const reference =
      relative === "engine.json" ? engineMeta : Path.join(engineRoot, relative);
    if (
      !fs.existsSync(reference) ||
      !fs.readFileSync(ejected).equals(fs.readFileSync(reference))
    ) {
      differences.push(posix(relative));
    }
  }
  return differences.sort();
};

/**
 * Warn when a project has an ejected GB engine, because the WSC product build
 * always compiles the ported engine from appData/engine and ignores the eject.
 * Files identical to the stock engine need no warning.
 */
export const warnWscIgnoresEjectedEngine = (
  projectRoot: string,
  warnings: (message: string) => void,
  stock: StockEngineRoots = {},
): string[] => {
  const ejectedRoot = Path.join(projectRoot, "assets", "engine");
  if (
    !fs.existsSync(Path.join(ejectedRoot, "engine.json")) &&
    !fs.existsSync(Path.join(ejectedRoot, "engine_version"))
  ) {
    return [];
  }
  const differences = ejectedEngineDifferences(ejectedRoot, stock);
  if (differences.length > 0) {
    warnings(
      l10n("WARNING_WSC_IGNORES_EJECTED_ENGINE", {
        files: differences.join("\n"),
      }),
    );
  }
  return differences;
};
