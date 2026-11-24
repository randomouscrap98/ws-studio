import { FontData, lexTextWithMapping } from "shared/lib/helpers/fonts";
import {
  wrapGlyphs,
  WrappedLine,
  WrapGlyph,
} from "shared/lib/helpers/textWrap";
import { assetURL } from "shared/lib/helpers/assets";
import { TILE_SIZE } from "consts";
import { FontAsset } from "shared/lib/resources/types";

const DOLLAR_CHAR = 36;
const HASH_CHAR = 35;
const ZERO_CHAR = 48;

// Same colour index the compiler's font importer uses (lib/fonts/fontData.ts)
// so the preview wraps with the engine's recode and width tables.
const fontColorIndex = (r: number, g: number, b: number): number => {
  if (g > 249 || (r > 249 && b > 249)) {
    return 255; // transparent
  }
  if (g < 65) {
    return 3;
  }
  if (g < 130) {
    return 2;
  }
  if (g < 205) {
    return 1;
  }
  return 0;
};

export const drawFrame = (
  ctx: CanvasRenderingContext2D,
  img: HTMLImageElement,
  width: number,
  height: number,
) => {
  ctx.drawImage(img, 0, 16, 8, 8, 0, (height - 1) * 8, 8, 8); // BL
  ctx.drawImage(img, 16, 16, 8, 8, (width - 1) * 8, (height - 1) * 8, 8, 8); // BR
  for (let i = 0; i < height - 2; i++) {
    ctx.drawImage(img, 0, 8, 8, 8, 0, (i + 1) * 8, 8, 8); // L
    ctx.drawImage(img, 16, 8, 8, 8, (width - 1) * 8, (i + 1) * 8, 8, 8); // R
  }
  for (let i = 0; i < width - 2; i++) {
    ctx.drawImage(img, 8, 16, 8, 8, (i + 1) * 8, (height - 1) * 8, 8, 8); // B
    ctx.drawImage(img, 8, 0, 8, 8, (i + 1) * 8, 0, 8, 8); // T
  }
  ctx.drawImage(img, 0, 0, 8, 8, 0, 0, 8, 8); // TL
  ctx.drawImage(img, 16, 0, 8, 8, (width - 1) * 8, 0, 8, 8); // TR
  for (let i = 0; i < height - 2; i++) {
    for (let j = 0; j < width - 2; j++) {
      ctx.drawImage(img, 8, 8, 8, 8, (j + 1) * 8, (i + 1) * 8, 8, 8); // C
    }
  }
};

export const drawFill = (
  ctx: CanvasRenderingContext2D,
  img: HTMLImageElement,
  width: number,
  height: number,
) => {
  for (let i = 0; i < height; i++) {
    for (let j = 0; j < width; j++) {
      ctx.drawImage(img, 8, 8, 8, 8, j * 8, i * 8, 8, 8); // C
    }
  }
};

const loadImage = async (src: string): Promise<HTMLImageElement> => {
  return new Promise((resolve, reject) => {
    const img = new Image();
    img.src = src;
    img.onload = () => {
      resolve(img);
    };
    img.onerror = (error) => {
      reject(error);
    };
  });
};

export const loadFont = async (font: FontAsset): Promise<FontData> => {
  const fontFilename = assetURL("fonts", font);
  const img = await loadImage(fontFilename);
  let isMono = true;

  // Make green background color transparent
  const tmpCanvas = document.createElement("canvas");
  const tmpCtx = tmpCanvas.getContext("2d");
  if (!tmpCtx) {
    throw new Error("Unable to get canvas context while loading font");
  }
  tmpCtx.drawImage(img, 0, 0);
  const imgData = tmpCtx?.getImageData(0, 0, img.width, img.height);
  const charsX = Math.floor(img.width / 8);
  const charsY = Math.floor(img.height / 8);

  // The engine renders from unique, horizontally trimmed glyph tiles and a
  // recode table built in cell order.  Rebuild both here so wrapping and
  // drawing use the same widths as the compiled font, not the raw glyph
  // cells (which repeat identical tiles).
  const cells: { width: number; key: string }[] = [];
  if (imgData) {
    for (let yi = 0; yi < charsY; yi++) {
      for (let xi = 0; xi < charsX; xi++) {
        const data: number[] = [];
        let minX = 8;
        let maxX = -1;
        for (let y = 0; y < 8; y++) {
          for (let x = 0; x < 8; x++) {
            const i = 4 * ((yi * 8 + y) * img.width + xi * 8 + x);
            const value = fontColorIndex(
              imgData.data[i],
              imgData.data[i + 1],
              imgData.data[i + 2],
            );
            data.push(value);
            if (value !== 255) {
              if (x < minX) {
                minX = x;
              }
              if (x > maxX) {
                maxX = x;
              }
            }
          }
        }
        const width = Math.max(0, maxX - minX + 1);
        if (width < 8) {
          isMono = false;
        }
        const trimmed: number[] = [];
        for (let y = 0; y < 8; y++) {
          for (let x = 0; x < 8; x++) {
            trimmed.push(
              x < width ? data[y * 8 + minX + x] : 255,
            );
          }
        }
        cells.push({ width, key: `${width}_${JSON.stringify(trimmed)}` });
      }
    }
  }

  const uniqueTiles: { width: number }[] = [];
  const uniqueIndex = new Map<string, number>();
  const cellIndex = cells.map((cell) => {
    const found = uniqueIndex.get(cell.key);
    if (found !== undefined) {
      return found;
    }
    const index = uniqueTiles.length;
    uniqueIndex.set(cell.key, index);
    uniqueTiles.push({ width: cell.width });
    return index;
  });
  const table = (charsY < 16 ? new Array(32).fill(0) : []).concat(cellIndex);
  // loadFontData stores only explicit recode overrides (-1 otherwise).
  font.table.forEach((value, index) => {
    if (value === -1) {
      return;
    }
    while (table.length <= index) {
      table.push(0);
    }
    table[index] = value;
  });

  return {
    id: font.id,
    img,
    isMono,
    widths: uniqueTiles.map((tile) => tile.width),
    mapping: font.mapping,
    table,
  };
};

interface PreviewGlyph extends WrapGlyph {
  code?: number;
  font?: FontData;
  gotoxy?: { x: number; y: number; relative?: boolean };
}

const glyphIndex = (font: FontData, code: number): number => {
  let charIndex = font.table[code];
  if (charIndex === -1) {
    const tileHeight = Math.floor(font.img.height / 8);
    charIndex = (code - (tileHeight < 16 ? 32 : 0)) % font.widths.length;
  }
  return charIndex;
};

const previewGlyphs = (
  text: string,
  fontsData: Record<string, FontData>,
  defaultFontId: string,
  fallbackFontId: string,
): PreviewGlyph[] => {
  let font = fontsData[defaultFontId];
  if (!font) {
    font = fontsData[fallbackFontId];
  }
  if (!font) {
    return [];
  }

  const glyphs: PreviewGlyph[] = [];
  const currentFont = () => font;

  const addChar = (code: number) => {
    const activeFont = currentFont();
    const charIndex = glyphIndex(activeFont, code);
    glyphs.push({
      text: String.fromCharCode(code),
      code,
      font: activeFont,
      width: activeFont.widths[charIndex] ?? 0,
    });
  };

  const textTokens = lexTextWithMapping(text, fontsData, font.id, false);

  textTokens.forEach((token) => {
    if (token.type === "text") {
      const string = token.previewValue ?? token.value;
      let i = 0;

      while (i < string.length) {
        const char = string[i];

        // Newline - encodeString() above causes all newlines to be represented as \012
        if (
          char === "\\" &&
          string[i + 1] === "0" &&
          string[i + 2] === "1" &&
          string[i + 3] === "2"
        ) {
          glyphs.push({ text: "", width: 0, newline: true });
          i += 4;
          continue;
        }
        if (char === "\n" || char === "\r") {
          glyphs.push({ text: "", width: 0, newline: true });
          i++;
          continue;
        }

        addChar(char.codePointAt(0) ?? 0);
        i++;
      }
    } else if (token.type === "variable" && token.fixedLength !== undefined) {
      for (let c = 0; c < token.fixedLength - 1; c++) {
        addChar(ZERO_CHAR);
      }
      addChar(DOLLAR_CHAR);
    } else if (token.type === "variable") {
      addChar(DOLLAR_CHAR);
      addChar(DOLLAR_CHAR);
      addChar(DOLLAR_CHAR);
    } else if (token.type === "char") {
      addChar(HASH_CHAR);
    } else if (token.type === "font") {
      const newFont = fontsData[token.fontId];
      if (newFont) {
        font = newFont;
      }
    } else if (token.type === "gotoxy") {
      glyphs.push({
        text: "",
        width: 0,
        resetLine: true,
        gotoxy: { x: token.x, y: token.y, relative: token.relative },
      });
    }
  });

  return glyphs;
};

/**
 * Lines the WSC engine would print for this preview text at `maxWidthPx`.
 * A width of 0 disables wrapping (GB previews and explicit overlay text).
 */
export const measureTextLines = (
  text: string,
  maxWidthPx: number,
  fontsData: Record<string, FontData>,
  defaultFontId: string,
  fallbackFontId: string,
): WrappedLine[] =>
  wrapGlyphs(
    previewGlyphs(text, fontsData, defaultFontId, fallbackFontId),
    maxWidthPx,
  );

export const drawText = (
  ctx: CanvasRenderingContext2D,
  text: string,
  xOffset: number,
  yOffset: number,
  maxHeight: number,
  fontsData: Record<string, FontData>,
  defaultFontId: string,
  fallbackFontId: string,
  maxWidthPx = 0,
) => {
  const font = fontsData[defaultFontId] || fontsData[fallbackFontId];
  if (!font) {
    return;
  }

  const glyphs = previewGlyphs(text, fontsData, defaultFontId, fallbackFontId);
  const lines = wrapGlyphs(glyphs, maxWidthPx);

  let drawX = 0;
  let drawY = 0;
  let leftX = 0;

  lines.forEach((line, lineIndex) => {
    if (lineIndex > 0) {
      drawY += 8;
    }
    drawX = leftX;

    line.glyphs.forEach((glyph) => {
      if (glyph.gotoxy) {
        if (glyph.gotoxy.relative) {
          if (glyph.gotoxy.x > 0) {
            drawX =
              (Math.floor(drawX / TILE_SIZE) + (glyph.gotoxy.x - 1)) *
              TILE_SIZE;
          } else if (glyph.gotoxy.x < 0) {
            drawX =
              (Math.floor(drawX / TILE_SIZE) + glyph.gotoxy.x) * TILE_SIZE;
          }
          if (glyph.gotoxy.y > 0) {
            drawY =
              (Math.floor(drawY / TILE_SIZE) + (glyph.gotoxy.y - 1)) *
              TILE_SIZE;
          } else if (glyph.gotoxy.y < 0) {
            drawY =
              (Math.floor(drawY / TILE_SIZE) + glyph.gotoxy.y) * TILE_SIZE;
          }
        } else {
          drawX = (glyph.gotoxy.x - 1) * TILE_SIZE - xOffset;
          drawY = (glyph.gotoxy.y - 1) * TILE_SIZE - yOffset;
        }
        leftX = drawX;
        return;
      }

      if (!glyph.font || glyph.code === undefined) {
        return;
      }
      if (drawY >= maxHeight * 8) {
        return;
      }
      const charIndex = glyphIndex(glyph.font, glyph.code);
      const lookupX = charIndex % 16;
      const lookupY = Math.floor(charIndex / 16);
      ctx.drawImage(
        glyph.font.img,
        lookupX * 8,
        lookupY * 8,
        glyph.width,
        8,
        drawX + xOffset,
        drawY + yOffset,
        glyph.width,
        8,
      );
      drawX += glyph.width;
    });
  });
};
