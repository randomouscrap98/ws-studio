import { execFileSync } from "child_process";
import path from "path";
import { wrapGlyphs, wrapText } from "shared/lib/helpers/textWrap";

/**
 * Expected values are from:
 *   python3 wsc/tools/text_wrap_oracle.py
 * which uses wsc/tools/text_oracle.py and the exported VWF font table on the
 * C38 dialogue text (`VAR_QUEST10 = 32767`).  The test reruns the oracle when
 * the WSC export exists and falls back to this snapshot otherwise.
 */
const FALLBACK = {
  text: "The ancient chest contains 32767 shiny gold pieces\ninside it.",
  widths: {
    T: 7,
    h: 7,
    e: 7,
    " ": 4,
    a: 7,
    n: 7,
    c: 7,
    i: 3,
    t: 6,
    s: 7,
    o: 7,
    "3": 8,
    "2": 8,
    "7": 8,
    "6": 8,
    y: 7,
    g: 7,
    l: 3,
    d: 7,
    p: 7,
    "\n": 4,
    ".": 3,
  } as Record<string, number>,
  lines: {
    "26": [
      "The ancient chest contains 32767",
      " shiny gold pieces",
      "inside it.",
    ],
    "16": [
      "The ancient chest co",
      "ntains 32767 shiny g",
      "old pieces",
      "inside it.",
    ],
  } as Record<string, string[]>,
};

const loadOracle = () => {
  const root = path.resolve(__dirname, "../../..");
  try {
    const output = execFileSync(
      "python3",
      [path.join(root, "wsc/tools/text_wrap_oracle.py")],
      { cwd: root, encoding: "utf8" },
    );
    return JSON.parse(output) as typeof FALLBACK;
  } catch {
    return FALLBACK;
  }
};

const oracle = loadOracle();
const widthOf = (char: string) => oracle.widths[char] ?? 0;

test("C38 dialogue wraps at 26 columns like text_oracle", () => {
  expect(wrapText(oracle.text, 26 * 8, widthOf)).toEqual(oracle.lines["26"]);
});

test("C38 dialogue wraps at 16 columns like text_oracle", () => {
  expect(wrapText(oracle.text, 16 * 8, widthOf)).toEqual(oracle.lines["16"]);
});

test("wrap width 0 keeps only explicit newlines", () => {
  expect(wrapText(oracle.text, 0, widthOf)).toEqual(oracle.text.split("\n"));
});

test("wrapping is per character, not at spaces", () => {
  const lines = wrapGlyphs(
    [
      { text: "a", width: 8 },
      { text: "b", width: 8 },
      { text: "c", width: 8 },
    ],
    20,
  ).map((line) => line.glyphs.map((glyph) => glyph.text).join(""));
  expect(lines).toEqual(["ab", "c"]);
});
