import psTree from "ps-tree";
import { promisify } from "util";
import type { ChildProcess } from "./spawn";

const psTreeAsync = promisify(psTree);

/** Kill a spawned command and everything it spawned (make → gcc → cc1). */
export const killProcessTree = async (child: ChildProcess): Promise<void> => {
  if (child.pid === undefined) {
    return;
  }
  for (const descendant of await psTreeAsync(child.pid)) {
    try {
      process.kill(Number(descendant.PID));
    } catch {}
  }
  try {
    child.kill();
  } catch {}
};
