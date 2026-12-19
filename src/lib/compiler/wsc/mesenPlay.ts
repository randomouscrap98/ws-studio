import { SYSTEM_DEFAULT_APP } from "consts";
import {
  resolveMesenPath,
  type MesenSource,
  type MesenVersionCheck,
} from "./mesen";

/**
 * Normalise the stored `emulatorPath` app setting for Mesen resolution.
 *
 * Legacy settings predate Mesen Play: `""` meant the in-editor binjgb
 * window and `SYSTEM_DEFAULT_APP` meant "open with the system default
 * app". Both now mean auto-detect, so they (and blank / non-string
 * values) normalise to `undefined`. Any other string is treated as an
 * explicit Mesen binary path.
 */
export const normalizeMesenSetting = (setting: unknown): string | undefined => {
  if (typeof setting !== "string") {
    return undefined;
  }
  const trimmed = setting.trim();
  if (trimmed === "" || trimmed === SYSTEM_DEFAULT_APP) {
    return undefined;
  }
  return trimmed;
};

/** True when the stored setting asks for auto-detection (legacy or unset). */
export const isAutoMesenSetting = (setting: unknown): boolean =>
  normalizeMesenSetting(setting) === undefined;

/**
 * Resolve Mesen for Play from the raw stored setting: legacy unset /
 * system-default values auto-detect (PATH, then the downloaded copy),
 * any other string is used as the Mesen path.
 */
export const resolveMesenForPlay = (opts: {
  setting?: unknown;
  pathEnv?: string;
  appDataDir: string;
}): { path: string; source: MesenSource } | undefined =>
  resolveMesenPath({
    setting: normalizeMesenSetting(opts.setting),
    pathEnv: opts.pathEnv,
    appDataDir: opts.appDataDir,
  });

export type MesenLaunchDecision = {
  launch: boolean;
  level: "ok" | "warn" | "error";
  message: string;
};

/**
 * Gate a Mesen launch on its version check and any missing shared
 * libraries (checked after a fresh download). An unrecognised build
 * still launches with a warning; a failed check or missing libraries
 * does not launch.
 */
export const decideMesenLaunch = (
  check: MesenVersionCheck,
  missingLibs: readonly string[] = [],
): MesenLaunchDecision => {
  if (check.status === "error") {
    return { launch: false, level: "error", message: check.message };
  }
  if (missingLibs.length > 0) {
    return {
      launch: false,
      level: "error",
      message: `Mesen at ${check.path} is missing shared libraries: ${missingLibs.join(", ")}`,
    };
  }
  if (check.status === "warn") {
    return { launch: true, level: "warn", message: check.message };
  }
  return { launch: true, level: "ok", message: check.message };
};
