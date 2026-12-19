import fs from "fs";
import os from "os";
import Path from "path";
import {
  checkToolchain,
  compareRevisionVersions,
  DEFAULT_WONDERFUL_ROOT,
  readInstalledPackages,
  REQUIRED_TOOLCHAIN_FILES,
  resolveToolchainRoot,
  type ToolchainCheck,
} from "../../../src/lib/compiler/wsc/toolchain";
import manifest from "../../../src/lib/compiler/wsc/wonderfulPackages.json";

const TESTED_PACKAGES: Record<string, string> = Object.fromEntries(
  manifest.packages.map((pkg) => [pkg.name, pkg.version] as const),
);

let tempDirs: string[] = [];

const makeTempDir = () => {
  const dir = fs.mkdtempSync(Path.join(os.tmpdir(), "wonderful-toolchain-"));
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

const createToolchainTree = (opts?: {
  versions?: Record<string, string | null>;
  skipDb?: boolean;
}): string => {
  const root = makeTempDir();
  for (const relativeFile of REQUIRED_TOOLCHAIN_FILES) {
    const filePath = Path.join(root, relativeFile);
    fs.mkdirSync(Path.dirname(filePath), { recursive: true });
    fs.writeFileSync(filePath, "");
  }
  if (!opts?.skipDb) {
    for (const [name, testedVersion] of Object.entries(TESTED_PACKAGES)) {
      const override = opts?.versions?.[name];
      if (override === null) {
        continue;
      }
      writePackageDesc(root, name, override ?? testedVersion);
    }
  }
  return root;
};

const packageCheck = (check: ToolchainCheck, name: string) => {
  const found = check.packages.find((pkg) => pkg.name === name);
  if (!found) {
    throw new Error(`No package check for ${name}`);
  }
  return found;
};

test("valid tree with exact manifest versions is ok with no messages", () => {
  const root = createToolchainTree();
  const check = checkToolchain(root);

  expect(check.status).toBe("ok");
  expect(check.root).toBe(root);
  expect(check.missingFiles).toEqual([]);
  expect(check.messages).toEqual([]);
  expect(check.packages).toHaveLength(Object.keys(TESTED_PACKAGES).length);
  for (const pkg of check.packages) {
    expect(pkg.status).toBe("ok");
    expect(pkg.found).toBe(TESTED_PACKAGES[pkg.name]);
  }
});

test("missing required file is an error with its absolute path", () => {
  const root = createToolchainTree();
  const missingRelative = "target/wswan/medium/makedefs.mk";
  fs.rmSync(Path.join(root, missingRelative));

  const check = checkToolchain(root);
  const expectedPath = Path.join(root, missingRelative);

  expect(check.status).toBe("error");
  expect(check.missingFiles).toEqual([expectedPath]);
  expect(check.messages).toHaveLength(1);
  expect(check.messages[0]).toContain(missingRelative);
  expect(check.messages[0]).toContain(root);
  expect(check.messages[0]).toContain("/opt/wonderful");
  expect(check.messages[0]).toMatch(/incomplete|not found/i);
});

test("syslibs below minimum errors and older-than-tested warns", () => {
  const belowRoot = createToolchainTree({
    versions: { "target-wswan-syslibs": "0.2.0.r210.aaecdb8-1" },
  });
  const below = checkToolchain(belowRoot);
  const belowPkg = packageCheck(below, "target-wswan-syslibs");
  expect(below.status).toBe("error");
  expect(belowPkg.status).toBe("error");
  expect(belowPkg.message).toContain("0.2.0.r210.aaecdb8-1");
  expect(belowPkg.message).toContain("0.2.0.r212");
  expect(below.messages.some((m) => m.includes("target-wswan-syslibs"))).toBe(
    true,
  );

  const oldRoot = createToolchainTree({
    versions: { "target-wswan-syslibs": "0.2.0.r212.2295d71-1" },
  });
  const old = checkToolchain(oldRoot);
  const oldPkg = packageCheck(old, "target-wswan-syslibs");
  expect(old.status).toBe("warn");
  expect(oldPkg.status).toBe("warn");
  expect(oldPkg.message).toBe(
    `untested version 0.2.0.r212.2295d71-1, tested ${TESTED_PACKAGES["target-wswan-syslibs"]}`,
  );
});

test("package with different version warns", () => {
  const root = createToolchainTree({ versions: { "wf-lua": "5.4.8-1" } });
  const check = checkToolchain(root);
  const pkg = packageCheck(check, "wf-lua");

  expect(check.status).toBe("warn");
  expect(pkg.status).toBe("warn");
  expect(pkg.found).toBe("5.4.8-1");
  expect(pkg.message).toBe(
    `untested version 5.4.8-1, tested ${TESTED_PACKAGES["wf-lua"]}`,
  );
  expect(check.messages).toContain(
    `wf-lua: untested version 5.4.8-1, tested ${TESTED_PACKAGES["wf-lua"]}`,
  );
});

test("missing package is an error", () => {
  const root = createToolchainTree({ versions: { "wf-lua": null } });
  const check = checkToolchain(root);
  const pkg = packageCheck(check, "wf-lua");

  expect(check.status).toBe("error");
  expect(pkg.status).toBe("error");
  expect(pkg.found).toBeUndefined();
  expect(check.messages.some((m) => m.includes("wf-lua"))).toBe(true);
});

test("missing pacman database warns for every package while files still decide errors", () => {
  const root = createToolchainTree({ skipDb: true });
  const check = checkToolchain(root);

  expect(check.status).toBe("warn");
  expect(check.packages).toHaveLength(Object.keys(TESTED_PACKAGES).length);
  for (const pkg of check.packages) {
    expect(pkg.status).toBe("warn");
    expect(pkg.message).toBe("version unknown (no pacman database)");
    expect(pkg.found).toBeUndefined();
  }
  expect(check.messages).toHaveLength(Object.keys(TESTED_PACKAGES).length);

  fs.rmSync(Path.join(root, REQUIRED_TOOLCHAIN_FILES[0]));
  const broken = checkToolchain(root);
  expect(broken.status).toBe("error");
  expect(broken.missingFiles).toHaveLength(1);
  expect(broken.packages.every((pkg) => pkg.status === "warn")).toBe(true);
});

test("resolveToolchainRoot prefers setting then env then default", () => {
  const setting = "/custom/setting-root";
  const env = "/custom/env-root";

  expect(resolveToolchainRoot({ setting, env })).toEqual({
    root: Path.resolve(setting),
    source: "setting",
  });
  expect(resolveToolchainRoot({ env })).toEqual({
    root: Path.resolve(env),
    source: "env",
  });
  expect(resolveToolchainRoot({ setting: "   ", env })).toEqual({
    root: Path.resolve(env),
    source: "env",
  });
  expect(resolveToolchainRoot({ setting: "", env: "  " })).toEqual({
    root: Path.resolve(DEFAULT_WONDERFUL_ROOT),
    source: "default",
  });
  expect(resolveToolchainRoot({})).toEqual({
    root: Path.resolve(DEFAULT_WONDERFUL_ROOT),
    source: "default",
  });
});

test("compareRevisionVersions compares dotted base then rNNN revision", () => {
  const table: Array<[string, string, number]> = [
    ["0.2.0.r210.aaecdb8-1", "0.2.0.r212", -1],
    ["0.2.0.r212", "0.2.0.r267.2a32bd2-1", -1],
    ["0.3.0.r5.x-1", "0.2.0.r212", 1],
    ["0.2.0.r212.2295d71-1", "0.2.0.r212", 0],
    ["0.2.0.r212", "0.2.0.r212", 0],
    ["0.2.0", "0.2.0.r1", -1],
    ["0.2", "0.2.0", 0],
    ["1.0.0-1", "0.9.9-9", 1],
  ];

  for (const [a, b, expected] of table) {
    expect(Math.sign(compareRevisionVersions(a, b))).toBe(expected);
    expect(Math.sign(compareRevisionVersions(b, a))).toBe(
      expected === 0 ? 0 : -expected,
    );
  }
});

test("readInstalledPackages reads desc files and tolerates a missing database", () => {
  const root = createToolchainTree();
  const installed = readInstalledPackages(root);
  expect(installed["wf-lua"]).toBe(TESTED_PACKAGES["wf-lua"]);
  expect(installed["target-wswan-syslibs"]).toBe(
    TESTED_PACKAGES["target-wswan-syslibs"],
  );

  const emptyRoot = makeTempDir();
  expect(readInstalledPackages(emptyRoot)).toEqual({});
});

const realWonderfulInstalled = fs.existsSync("/opt/wonderful/pacman/db/local");

(realWonderfulInstalled ? it : it.skip)(
  "real /opt/wonderful install is complete and error-free",
  () => {
    // Exact "ok" is not asserted: the installed toolchain may lag the
    // rolling manifest's tested versions, which warns but is not an error.
    const check = checkToolchain("/opt/wonderful");
    expect(["ok", "warn"]).toContain(check.status);
    expect(check.missingFiles).toEqual([]);
    for (const pkg of check.packages) {
      expect(pkg.found).not.toBeUndefined();
    }
  },
);
