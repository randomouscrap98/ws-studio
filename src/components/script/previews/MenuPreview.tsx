import keyBy from "lodash/keyBy";
import uniq from "lodash/uniq";
import React, { FC, useEffect, useLayoutEffect, useRef, useState } from "react";
import { useAppSelector } from "store/hooks";
import { fontSelectors } from "store/features/entities/entitiesSelectors";
import { loadFont, drawFrame, drawText } from "./TextPreviewHelper";
import { assetURL } from "shared/lib/helpers/assets";
import { FontData } from "shared/lib/helpers/fonts";
import {
  WSC_GB_SCREEN_WIDTH,
  WSC_GB_SCREEN_WIDTH_PX,
  WSC_SCREEN_WIDTH,
  WSC_SCREEN_WIDTH_PX,
  WSC_SCREEN_HEIGHT,
  WSC_SCREEN_HEIGHT_PX,
} from "consts";

interface MenuPreviewProps {
  items: string[];
  layout: "dialogue" | "menu";
}

export const MenuPreview: FC<MenuPreviewProps> = ({ items, layout }) => {
  const uiVersion = useAppSelector((state) => state.editor.uiVersion);
  const gbMode = useAppSelector(
    (state) => state.project.present.settings.screenMode === "gb",
  );
  const fonts = useAppSelector((state) => fontSelectors.selectAll(state));
  const fontsLookup = useAppSelector((state) =>
    fontSelectors.selectEntities(state),
  );
  const defaultFontId = useAppSelector(
    (state) => state.project.present.settings.defaultFontId || fonts[0]?.id,
  );

  const [frameImage, setFrameImage] = useState<HTMLImageElement>();
  const [cursorImage, setCursorImage] = useState<HTMLImageElement>();
  const [fontsData, setFontsData] = useState<Record<string, FontData>>({});
  const [drawn, setDrawn] = useState<boolean>(false);
  const ref = useRef<HTMLCanvasElement>(null);

  const frameAsset = {
    id: "frame",
    name: "Window Frame",
    filename: `frame.png`,
    _v: uiVersion,
  };

  const frameAssetURL = assetURL("ui", frameAsset);

  const cursorAsset = {
    id: "cursor",
    name: "Window Cursor",
    filename: `cursor.png`,
    _v: uiVersion,
  };

  const cursorAssetURL = assetURL("ui", cursorAsset);

  useEffect(() => {
    async function fetchData() {
      const usedFontIds = uniq(
        items.flatMap((item) =>
          ([] as string[]).concat(
            defaultFontId,
            (String(item).match(/(!F:[0-9a-f-]+!)/g) || []) // Add fonts referenced in text
              .map((id) => id.substring(3).replace(/!$/, "")),
          ),
        ),
      );
      const usedFonts = usedFontIds.map((id) => fontsLookup[id] || fonts[0]);
      const usedFontData = await Promise.all(usedFonts.map(loadFont));
      setFontsData(keyBy(usedFontData, "id"));
    }
    fetchData();
  }, [defaultFontId, fonts, fontsLookup, items]);

  // Load frame image
  useEffect(() => {
    const img = new Image();
    img.src = frameAssetURL;
    img.onload = () => {
      setFrameImage(img);
    };
  }, [frameAssetURL]);

  // Load cursor image
  useEffect(() => {
    const img = new Image();
    img.src = cursorAssetURL;
    img.onload = () => {
      setCursorImage(img);
    };
  }, [cursorAssetURL]);

  useLayoutEffect(() => {
    if (ref.current && frameImage && cursorImage) {
      const canvas = ref.current;
      const ctx = canvas.getContext("2d");
      // eslint-disable-next-line no-self-assign
      canvas.width = canvas.width;
      if (ctx) {
        const isDialogue = layout === "dialogue";
        const screenWidthPx = gbMode
          ? WSC_GB_SCREEN_WIDTH_PX
          : WSC_SCREEN_WIDTH_PX;
        const screenWidth = gbMode ? WSC_GB_SCREEN_WIDTH : WSC_SCREEN_WIDTH;
        // The engine puts a right-half menu at hal_screen_w / 2 and gives a
        // choice the full width.  Both are framed boxes at the bottom edge.
        const tileWidth = isDialogue ? screenWidth : screenWidth / 2;
        const boxX = isDialogue ? 0 : tileWidth;
        const rowCount = isDialogue
          ? Math.min(items.length, 4)
          : items.length;
        const tileHeight = rowCount + 2;
        const boxY = WSC_SCREEN_HEIGHT - tileHeight;
        const textX = 2;
        const frameInset = 1;
        const wrapWidth = (tileWidth - frameInset - textX) * 8;

        canvas.width = screenWidthPx;
        canvas.height = WSC_SCREEN_HEIGHT_PX;
        ctx.save();
        ctx.translate(boxX * 8, boxY * 8);
        drawFrame(ctx, frameImage, tileWidth, tileHeight);
        ctx.restore();

        items.forEach((item, i) => {
          const x = isDialogue
            ? (textX + 9 * Math.floor(i / 4)) * 8
            : (boxX + textX) * 8;
          const y =
            (boxY + 1 + (isDialogue ? i % 4 : i)) * 8;
          drawText(
            ctx,
            item || `Item ${i + 1}`,
            x,
            y,
            Infinity,
            fontsData,
            defaultFontId,
            fonts[0]?.id,
            wrapWidth,
          );
        });
        ctx.drawImage(cursorImage, boxX * 8 + 8, boxY * 8 + 8);
      }
      setDrawn(true);
    }
  }, [
    ref,
    frameImage,
    fontsData,
    defaultFontId,
    fonts,
    layout,
    items,
    cursorImage,
    gbMode,
  ]);

  return (
    <canvas
      ref={ref}
      width={gbMode ? WSC_GB_SCREEN_WIDTH_PX : WSC_SCREEN_WIDTH_PX}
      height={WSC_SCREEN_HEIGHT_PX}
      style={{
        width: (gbMode ? WSC_GB_SCREEN_WIDTH_PX : WSC_SCREEN_WIDTH_PX) * 1.5,
        height: WSC_SCREEN_HEIGHT_PX * 1.5,
        imageRendering: "pixelated",
        boxShadow: "5px 5px 10px 0px rgba(0,0,0,0.5)",
        borderRadius: 4,
        opacity: drawn ? 1 : 0,
      }}
    />
  );
};
