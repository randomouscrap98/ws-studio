import { saveSignatureSource } from "lib/compiler/compileData";
import type { ProjectResources } from "shared/lib/resources/types";

// What a fresh load (make:wsc) gives: load stamps, inodes, font metadata,
// directory-order asset lists, loader key order.
const loaded = {
  settings: { screenMode: "full", startSceneId: "s1" },
  scenes: [{ id: "s1", name: "A" }, { id: "s2", name: "B" }],
  variables: [{ id: "v1", name: "x" }],
  backgrounds: [
    { id: "b2", _v: 111, inode: "9", name: "two" },
    { id: "b1", _v: 111, inode: "8", name: "one" },
  ],
  sprites: [{ id: "p1", inode: "7", name: "hero" }],
  fonts: [{ id: "f1", inode: "6", name: "gbs", table: [-1, 0], mapping: {} }],
  avatars: [],
  emotes: [],
  music: [],
  sounds: [],
  tilesets: [],
} as unknown as ProjectResources;

// The editor's Redux state for the same project.
const editor = {
  tilesets: [],
  sounds: [],
  music: [],
  emotes: [],
  avatars: [],
  fonts: [{ name: "gbs", id: "f1" }],
  sprites: [{ name: "hero", id: "p1" }],
  backgrounds: [
    { name: "one", id: "b1", _v: 222 },
    { name: "two", id: "b2", _v: 222 },
  ],
  variables: [{ name: "x", id: "v1" }],
  scenes: [{ name: "A", id: "s1" }, { name: "B", id: "s2" }],
  settings: { startSceneId: "s1", screenMode: "gb" },
} as unknown as ProjectResources;

test("editor state and a fresh load give the same save signature input", () => {
  expect(saveSignatureSource(editor)).toBe(saveSignatureSource(loaded));
});

test("scene order still changes the save signature input", () => {
  const reordered = {
    ...loaded,
    scenes: [...loaded.scenes].reverse(),
  } as ProjectResources;
  expect(saveSignatureSource(reordered)).not.toBe(saveSignatureSource(loaded));
});

test("project content changes the save signature input", () => {
  const renamed = {
    ...loaded,
    variables: [{ id: "v1", name: "y" }],
  } as unknown as ProjectResources;
  expect(saveSignatureSource(renamed)).not.toBe(saveSignatureSource(loaded));
});
