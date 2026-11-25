import fs from "fs";
import os from "os";
import Path from "path";
import {
  ejectedEngineDifferences,
  warnWscIgnoresEjectedEngine,
} from "../../src/lib/compiler/ejectedEngineWarning";
import { clearL10NData, setL10NData } from "../../src/shared/lib/lang/l10n";

const temporaryDir = (): string =>
  fs.mkdtempSync(Path.join(os.tmpdir(), "ejected-engine-test-"));

const write = (dir: string, name: string, contents: string) => {
  const path = Path.join(dir, name);
  fs.mkdirSync(Path.dirname(path), { recursive: true });
  fs.writeFileSync(path, contents);
};

const engineFixture = () => {
  const root = temporaryDir();
  const stock = Path.join(root, "stock");
  const ejected = Path.join(root, "project", "assets", "engine");
  write(stock, "engine.json", '{"version":"4.3.2"}\n');
  write(stock, "src/same.c", "same\n");
  write(stock, "src/diff.c", "stock\n");
  write(ejected, "engine.json", '{"version":"4.3.2"}\n');
  write(ejected, "src/same.c", "same\n");
  write(ejected, "src/diff.c", "ejected\n");
  write(ejected, "src/extra.c", "extra\n");
  return {
    root,
    stockRoot: stock,
    stockMeta: Path.join(stock, "engine.json"),
    project: Path.join(root, "project"),
    ejected,
  };
};

beforeEach(() => {
  setL10NData({
    WARNING_WSC_IGNORES_EJECTED_ENGINE:
      "The WSC build ignores ejected engine files:\n{files}",
  });
});

afterEach(() => {
  clearL10NData();
});

test("lists only the ejected files that differ from the stock engine", () => {
  const fixture = engineFixture();
  expect(
    ejectedEngineDifferences(fixture.ejected, {
      engineRoot: fixture.stockRoot,
      engineMeta: fixture.stockMeta,
    }),
  ).toEqual(["src/diff.c", "src/extra.c"]);
});

test("warns with the differing files and stays quiet when identical", () => {
  const fixture = engineFixture();
  const warnings: string[] = [];
  const differences = warnWscIgnoresEjectedEngine(
    fixture.project,
    (message) => warnings.push(message),
    {
      engineRoot: fixture.stockRoot,
      engineMeta: fixture.stockMeta,
    },
  );
  expect(differences).toEqual(["src/diff.c", "src/extra.c"]);
  expect(warnings).toHaveLength(1);
  expect(warnings[0]).toContain("src/diff.c");
  expect(warnings[0]).toContain("src/extra.c");
  expect(warnings[0]).not.toContain("src/same.c");

  write(fixture.ejected, "src/diff.c", "stock\n");
  fs.rmSync(Path.join(fixture.ejected, "src", "extra.c"));
  warnings.length = 0;
  expect(
    warnWscIgnoresEjectedEngine(
      fixture.project,
      (message) => warnings.push(message),
      {
        engineRoot: fixture.stockRoot,
        engineMeta: fixture.stockMeta,
      },
    ),
  ).toEqual([]);
  expect(warnings).toHaveLength(0);
});

test("does nothing for a project without an ejected engine", () => {
  const warnings: string[] = [];
  expect(
    warnWscIgnoresEjectedEngine(temporaryDir(), (message) =>
      warnings.push(message),
    ),
  ).toEqual([]);
  expect(warnings).toHaveLength(0);
});
