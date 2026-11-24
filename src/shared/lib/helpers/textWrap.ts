/**
 * Per-character text wrapping shared by the editor previews.
 *
 * This mirrors the WSC engine (ui.c): a line breaks before the glyph that
 * would pass the wrap width, and an explicit newline always starts a new
 * line.  There is deliberately no word-boundary handling; the engine's C38
 * runtime layout wraps per character.
 */

export interface WrapGlyph {
  /** Text carried by this glyph (one character, or the placeholder text). */
  text: string;
  /** Rendered width in pixels. */
  width: number;
  /** Explicit newline; no glyph is drawn and the width is ignored. */
  newline?: boolean;
  /** Control code (gotoxy) that resets the current line width. */
  resetLine?: boolean;
}

export interface WrappedLine<T extends WrapGlyph = WrapGlyph> {
  glyphs: T[];
  width: number;
}

/**
 * Split glyphs into lines using the engine's per-character rule.
 *
 * A zero/negative width disables wrapping, which is how GB-mode previews and
 * explicit overlay text are drawn.
 */
export const wrapGlyphs = <T extends WrapGlyph>(
  glyphs: T[],
  maxWidthPx: number,
): WrappedLine<T>[] => {
  const lines: WrappedLine<T>[] = [{ glyphs: [], width: 0 }];
  const wrap = maxWidthPx > 0;

  for (const glyph of glyphs) {
    const line = lines[lines.length - 1];
    if (glyph.newline) {
      lines.push({ glyphs: [], width: 0 });
      continue;
    }
    if (glyph.resetLine) {
      line.glyphs.push(glyph);
      line.width = 0;
      continue;
    }
    if (wrap && line.width > 0 && line.width + glyph.width > maxWidthPx) {
      lines.push({ glyphs: [glyph], width: glyph.width });
    } else {
      line.glyphs.push(glyph);
      line.width += glyph.width;
    }
  }
  return lines;
};

/** Number of rows the engine would use for these glyphs. */
export const wrappedLineCount = (
  glyphs: WrapGlyph[],
  maxWidthPx: number,
): number => wrapGlyphs(glyphs, maxWidthPx).length;

const isNewlineChar = (char: string): boolean =>
  char === "\n" || char === "\r";

/**
 * Wrap a plain display string.  `\\012` escapes (the engine's newline code)
 * are treated like a real newline and are not included in the output.
 */
export const wrapText = (
  text: string,
  maxWidthPx: number,
  widthOf: (char: string) => number,
): string[] => {
  const glyphs: WrapGlyph[] = [];
  for (let i = 0; i < text.length; i++) {
    const char = text[i];
    if (
      char === "\\" &&
      text[i + 1] === "0" &&
      text[i + 2] === "1" &&
      text[i + 3] === "2"
    ) {
      glyphs.push({ text: "", width: 0, newline: true });
      i += 3;
      continue;
    }
    if (isNewlineChar(char)) {
      glyphs.push({ text: "", width: 0, newline: true });
      continue;
    }
    glyphs.push({ text: char, width: widthOf(char) });
  }
  return wrapGlyphs(glyphs, maxWidthPx).map((line) =>
    line.glyphs
      .filter((glyph) => !glyph.newline && !glyph.resetLine)
      .map((glyph) => glyph.text)
      .join(""),
  );
};
