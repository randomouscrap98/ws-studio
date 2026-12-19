import fs from "fs";
import os from "os";
import Path from "path";
import { resolveWscRoot } from "../../../src/lib/compiler/wsc/buildWsc";

type ProcessWithResourcesPath = NodeJS.Process & {
  resourcesPath?: string;
};

const proc = process as ProcessWithResourcesPath;
const ORIGINAL_RESOURCES_PATH = proc.resourcesPath;

let tempDirs: string[] = [];

const makeTempDir = (prefix: string): string => {
  const dir = fs.mkdtempSync(Path.join(os.tmpdir(), prefix));
  tempDirs.push(dir);
  return dir;
};

const makeWscRoot = (prefix: string): string => {
  const root = makeTempDir(prefix);
  const productDir = Path.join(root, "wsc", "product");
  fs.mkdirSync(productDir, { recursive: true });
  fs.writeFileSync(Path.join(productDir, "Makefile"), "# stub\n");
  return root;
};

afterEach(() => {
  if (ORIGINAL_RESOURCES_PATH === undefined) {
    Reflect.deleteProperty(proc, "resourcesPath");
  } else {
    proc.resourcesPath = ORIGINAL_RESOURCES_PATH;
  }
  for (const dir of tempDirs) {
    fs.rmSync(dir, { recursive: true, force: true });
  }
  tempDirs = [];
});

test("returns resourcesPath when it holds wsc/product/Makefile", () => {
  const resourcesRoot = makeWscRoot("gbs-resources-");
  const elsewhere = makeTempDir("gbs-elsewhere-");
  proc.resourcesPath = resourcesRoot;
  expect(resolveWscRoot(elsewhere)).toBe(resourcesRoot);
});

test("walks up from start when resourcesPath is unset", () => {
  const root = makeWscRoot("gbs-walkup-");
  const nested = Path.join(root, "a", "b");
  fs.mkdirSync(nested, { recursive: true });
  Reflect.deleteProperty(proc, "resourcesPath");
  expect(resolveWscRoot(nested)).toBe(root);
});

test("walks up from start when resourcesPath points elsewhere", () => {
  const root = makeWscRoot("gbs-walkup-");
  const nested = Path.join(root, "a", "b");
  fs.mkdirSync(nested, { recursive: true });
  proc.resourcesPath = makeTempDir("gbs-no-wsc-");
  expect(resolveWscRoot(nested)).toBe(root);
});
