/** Native WonderSwan Color refresh rate (one engine tick per frame). */
export const WSC_FRAMES_PER_SECOND = 75.47;

/** Game Boy timing, used by GB-compatible exports and the oracle tests. */
export const DEFAULT_FRAMES_PER_SECOND = 60;

/** Default tick rate for a WSC project in the given screen mode. */
export const framesPerSecondForScreenMode = (
  screenMode: "full" | "gb" | undefined,
): number =>
  screenMode === "gb" ? DEFAULT_FRAMES_PER_SECOND : WSC_FRAMES_PER_SECOND;

/**
 * Integer ratio for expression evaluation (the GBVM RPN stack is 16-bit).
 * Integer frame rates stay exact; fractional rates are doubled so 75.47
 * becomes 151/2 = 75.5, which is the closest integer ratio with a small
 * enough multiplier for the maximum event duration (60 seconds).
 */
export const framesPerSecondRatio = (
  framesPerSecond: number,
): { multiplier: number; divisor: number } => {
  if (Number.isInteger(framesPerSecond)) {
    return { multiplier: framesPerSecond, divisor: 1 };
  }
  return { multiplier: Math.round(framesPerSecond * 2), divisor: 2 };
};
