import ScriptBuilder from "../../src/lib/compiler/scriptBuilder/scriptBuilder";
import {
  compileSceneProjectiles,
  type PrecompiledScene,
} from "../../src/lib/compiler/generateGBVMData";
import { projectileStateTest } from "./_files/data/projectiles";
import { compile as compileCameraShake } from "../../src/lib/events/eventCameraShake";
import { compile as compileTimerScriptSet } from "../../src/lib/events/eventTimerScriptSet";
import { compile as compileTextSetSound } from "../../src/lib/events/eventTextSetSound";
import { DEFAULT_FRAMES_PER_SECOND, framesPerSecondRatio } from "shared/lib/compiler/frames";
import { lexText } from "shared/lib/compiler/lexText";

const WSC_FPS = 75.47;

const createBuilder = (framesPerSecond?: number) => {
  const output: string[] = [];
  const scene = {
    id: "scene1",
    name: "Scene 1",
    symbol: "scene_1",
    width: 20,
    height: 18,
    actors: [],
    triggers: [],
    projectiles: [],
  } as unknown as PrecompiledScene;
  const sb = new ScriptBuilder(output, {
    scriptEventHandlers: {},
    scene,
    framesPerSecond,
  } as never);
  return { sb, output };
};

test("wait 0.1 seconds converts with the selected frame rate", () => {
  const at60 = createBuilder(DEFAULT_FRAMES_PER_SECOND);
  at60.sb.waitScriptValue({ type: "number", value: 0.1 }, "time");
  expect(at60.output.join("\n")).toContain("; Wait 6 frames");

  const at75 = createBuilder(WSC_FPS);
  at75.sb.waitScriptValue({ type: "number", value: 0.1 }, "time");
  expect(at75.output.join("\n")).toContain("; Wait 8 frames");
});

test("variable waits use the integer ratio for the selected frame rate", () => {
  const at75 = createBuilder(WSC_FPS);
  at75.sb.waitScriptValue({ type: "variable", value: "L0" }, "time");
  const output = at75.output.join("\n");
  expect(output).toContain("; Wait frames time");
  expect(output).toContain("151");
  expect(output).toContain(".DIV");

  expect(framesPerSecondRatio(DEFAULT_FRAMES_PER_SECOND)).toEqual({
    multiplier: 60,
    divisor: 1,
  });
  expect(framesPerSecondRatio(WSC_FPS)).toEqual({
    multiplier: 151,
    divisor: 2,
  });
});

test("timer and camera shake events convert seconds with the frame rate", () => {
  const timerScriptSet = jest.fn();
  compileTimerScriptSet(
    { duration: 1, timer: 1, script: [] },
    {
      timerScriptSet,
      event: { symbol: "" },
      framesPerSecond: DEFAULT_FRAMES_PER_SECOND,
    } as never,
  );
  expect(timerScriptSet).toHaveBeenLastCalledWith(60, [], "", 1);

  compileTimerScriptSet(
    { duration: 1, timer: 1, script: [] },
    {
      timerScriptSet,
      event: { symbol: "" },
      framesPerSecond: WSC_FPS,
    } as never,
  );
  expect(timerScriptSet).toHaveBeenLastCalledWith(76, [], "", 1);

  const cameraShakeScriptValue = jest.fn();
  compileCameraShake(
    { time: 0.1, magnitude: { type: "number", value: 5 } },
    {
      cameraShakeScriptValue,
      framesPerSecond: DEFAULT_FRAMES_PER_SECOND,
    } as never,
  );
  expect(cameraShakeScriptValue).toHaveBeenLastCalledWith(true, false, 6, {
    type: "number",
    value: 5,
  });

  compileCameraShake(
    { time: 0.1, magnitude: { type: "number", value: 5 } },
    {
      cameraShakeScriptValue,
      framesPerSecond: WSC_FPS,
    } as never,
  );
  expect(cameraShakeScriptValue).toHaveBeenLastCalledWith(true, false, 8, {
    type: "number",
    value: 5,
  });
});

test("text sound duration keeps its floor rounding", () => {
  const textSetSoundBeep = jest.fn();
  compileTextSetSound(
    { type: "beep", pitch: 4, duration: 0.1 },
    {
      textSetSoundBeep,
      framesPerSecond: DEFAULT_FRAMES_PER_SECOND,
    } as never,
  );
  expect(textSetSoundBeep).toHaveBeenLastCalledWith(5, 6);

  compileTextSetSound(
    { type: "beep", pitch: 4, duration: 0.1 },
    {
      textSetSoundBeep,
      framesPerSecond: WSC_FPS,
    } as never,
  );
  expect(textSetSoundBeep).toHaveBeenLastCalledWith(5, 7);
});

test("text wait codes convert seconds with the frame rate", () => {
  const at60 = lexText("!W:1s!", DEFAULT_FRAMES_PER_SECOND).find(
    (token) => token.type === "wait",
  );
  const at75 = lexText("!W:1s!", WSC_FPS).find(
    (token) => token.type === "wait",
  );

  expect(at60?.type === "wait" && at60.frames).toBeCloseTo(60);
  expect(at75?.type === "wait" && at75.frames).toBeCloseTo(75.47);
});

test("projectile lifetime converts seconds with the frame rate", () => {
  const scene = projectileStateTest.scene as unknown as PrecompiledScene;
  const sprites = projectileStateTest.sprites as never;
  const at60 = compileSceneProjectiles(scene, 0, sprites, 60);
  const at75 = compileSceneProjectiles(scene, 0, sprites, WSC_FPS);

  expect(at60).toContain(".life_time = 60,");
  expect(at75).toContain(".life_time = 75,");
});
