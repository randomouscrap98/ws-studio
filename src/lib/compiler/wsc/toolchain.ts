import fs from "fs";
import Path from "path";
import manifest from "./wonderfulPackages.json";

export const DEFAULT_WONDERFUL_ROOT = "/opt/wonderful";

export type ToolchainSource = "setting" | "env" | "default";

/**
 * Resolve the Wonderful root directory.
 *
 * Precedence: a non-blank setting, then a non-blank environment value, then
 * the default `/opt/wonderful`. The returned root is always absolute.
 */
export const resolveToolchainRoot = (opts: {
  setting?: string;
  env?: string;
}): { root: string; source: ToolchainSource } => {
  const setting = opts.setting?.trim();
  if (setting) {
    return { root: Path.resolve(setting), source: "setting" };
  }
  const env = opts.env?.trim();
  if (env) {
    return { root: Path.resolve(env), source: "env" };
  }
  return { root: Path.resolve(DEFAULT_WONDERFUL_ROOT), source: "default" };
};

/** Files that must exist under the Wonderful root for a WSC build. */
export const REQUIRED_TOOLCHAIN_FILES: readonly string[] = [
  "target/wswan/medium/makedefs.mk",
  "bin/wf-wswantool",
  "toolchain/gcc-ia16-elf/bin/ia16-elf-gcc",
];

export type CheckStatus = "ok" | "warn" | "error";

const PACMAN_DB_DIR = Path.join("pacman", "db", "local");

/**
 * Read installed package versions from the local pacman database.
 *
 * Each `<name>-<version>/desc` file contains `%NAME%` and `%VERSION%` blocks.
 * Returns an empty object when the database directory does not exist.
 */
export const readInstalledPackages = (root: string): Record<string, string> => {
  const dbDir = Path.join(root, PACMAN_DB_DIR);
  const packages: Record<string, string> = {};

  let entries: fs.Dirent[];
  try {
    entries = fs.readdirSync(dbDir, { withFileTypes: true });
  } catch {
    return packages;
  }

  for (const entry of entries) {
    if (!entry.isDirectory()) {
      continue;
    }
    const descPath = Path.join(dbDir, entry.name, "desc");
    let desc: string;
    try {
      desc = fs.readFileSync(descPath, "utf8");
    } catch {
      continue;
    }

    const blocks = new Map<string, string>();
    let currentKey: string | null = null;
    let currentValue: string[] = [];
    const flush = () => {
      if (currentKey !== null) {
        blocks.set(currentKey, currentValue.join("\n").trim());
      }
      currentKey = null;
      currentValue = [];
    };
    for (const rawLine of desc.split(/\r?\n/)) {
      const line = rawLine.trim();
      if (!line) {
        flush();
        continue;
      }
      if (/^%[A-Z0-9_]+%$/.test(line)) {
        flush();
        currentKey = line.slice(1, -1);
        continue;
      }
      if (currentKey !== null) {
        currentValue.push(line);
      }
    }
    flush();

    const name = blocks.get("NAME");
    const version = blocks.get("VERSION");
    if (name && version) {
      packages[name] = version;
    }
  }

  return packages;
};

type ParsedRevisionVersion = {
  base: number[];
  revision: number;
};

/**
 * Parse a Wonderful package version into a dotted numeric base and an `rNNN`
 * revision count.
 *
 * Examples:
 *   "0.2.0.r210.aaecdb8-1" -> base [0, 2, 0], revision 210
 *   "0.2.0.r212"           -> base [0, 2, 0], revision 212
 *   "0.3.24-1"             -> base [0, 3, 24], revision 0
 *
 * The trailing `-<pkgrel>` and any hash tokens after `rNNN` are ignored.
 */
const parseRevisionVersion = (version: string): ParsedRevisionVersion => {
  const withoutPkgRel = version.replace(/-[^-]*$/, "");
  const tokens = withoutPkgRel.split(".");
  const revisionIndex = tokens.findIndex((token) => /^r\d+$/i.test(token));

  let baseTokens = tokens;
  let revision = 0;
  if (revisionIndex >= 0) {
    revision = Number.parseInt(tokens[revisionIndex].slice(1), 10) || 0;
    baseTokens = tokens.slice(0, revisionIndex);
  }

  const base = baseTokens.map((token) => {
    const match = /^\d+/.exec(token);
    return match ? Number.parseInt(match[0], 10) : 0;
  });

  return { base, revision };
};

/**
 * Compare two Wonderful package versions.
 *
 * Compares the dotted numeric base component-by-component first (missing
 * components count as 0), then the `rNNN` revision count. Returns a negative
 * number when a < b, zero when equal, and a positive number when a > b.
 */
export const compareRevisionVersions = (a: string, b: string): number => {
  const parsedA = parseRevisionVersion(a);
  const parsedB = parseRevisionVersion(b);
  const length = Math.max(parsedA.base.length, parsedB.base.length);

  for (let i = 0; i < length; i++) {
    const diff = (parsedA.base[i] ?? 0) - (parsedB.base[i] ?? 0);
    if (diff !== 0) {
      return diff < 0 ? -1 : 1;
    }
  }

  if (parsedA.revision !== parsedB.revision) {
    return parsedA.revision < parsedB.revision ? -1 : 1;
  }

  return 0;
};

export type ToolchainPackageCheck = {
  name: string;
  expected: string;
  found?: string;
  status: CheckStatus;
  message: string;
};

export type ToolchainCheck = {
  root: string;
  status: CheckStatus;
  missingFiles: string[];
  packages: ToolchainPackageCheck[];
  messages: string[];
};

const worstStatus = (a: CheckStatus, b: CheckStatus): CheckStatus => {
  const rank: Record<CheckStatus, number> = { ok: 0, warn: 1, error: 2 };
  return rank[a] >= rank[b] ? a : b;
};

type ManifestPackage = { name: string; version: string };
type Manifest = {
  minimums: Record<string, string>;
  packages: ManifestPackage[];
};

const wonderfulManifest = manifest as Manifest;

/**
 * Validate a Wonderful installation against the tested package manifest.
 *
 * Required files decide errors independently of package state. If the pacman
 * database directory is missing entirely, each package is reported as a
 * warning ("version unknown (no pacman database)") rather than an error; if
 * the database exists but lacks a package, that package is an error.
 */
export const checkToolchain = (root: string): ToolchainCheck => {
  const resolvedRoot = Path.resolve(root);
  const errors: string[] = [];
  const warnings: string[] = [];

  const missingFiles: string[] = [];
  for (const relativeFile of REQUIRED_TOOLCHAIN_FILES) {
    const absolutePath = Path.join(resolvedRoot, relativeFile);
    if (!fs.existsSync(absolutePath)) {
      missingFiles.push(absolutePath);
      errors.push(
        `Missing required file ${relativeFile}: the Wonderful install at ${resolvedRoot} is incomplete or not found. Only /opt/wonderful is supported by upstream.`,
      );
    }
  }

  const dbDir = Path.join(resolvedRoot, PACMAN_DB_DIR);
  const dbExists = fs.existsSync(dbDir);
  const installed = dbExists ? readInstalledPackages(resolvedRoot) : {};

  const packages: ToolchainPackageCheck[] = wonderfulManifest.packages.map(
    ({ name, version: expected }) => {
      if (!dbExists) {
        const message = "version unknown (no pacman database)";
        warnings.push(`${name}: ${message}`);
        return { name, expected, status: "warn", message };
      }

      const found = installed[name];
      if (found === undefined) {
        const message = `not installed (expected ${expected})`;
        errors.push(`${name}: ${message}`);
        return { name, expected, status: "error", message };
      }

      const minimum = wonderfulManifest.minimums[name];
      if (minimum && compareRevisionVersions(found, minimum) < 0) {
        const message = `installed ${found} is below minimum ${minimum}`;
        errors.push(`${name}: ${message}`);
        return { name, expected, found, status: "error", message };
      }

      if (found !== expected) {
        const message = `untested version ${found}, tested ${expected}`;
        warnings.push(`${name}: ${message}`);
        return { name, expected, found, status: "warn", message };
      }

      return {
        name,
        expected,
        found,
        status: "ok",
        message: `installed ${found} matches tested ${expected}`,
      };
    },
  );

  let status: CheckStatus = "ok";
  for (const pkg of packages) {
    status = worstStatus(status, pkg.status);
  }
  if (missingFiles.length > 0) {
    status = "error";
  }

  return {
    root: resolvedRoot,
    status,
    missingFiles,
    packages,
    messages: [...errors, ...warnings],
  };
};
