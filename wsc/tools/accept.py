#!/usr/bin/env python3
"""Run the ws-studio acceptance suites and print one line per suite.

Each suite writes its full output to wsc/build/accept/<name>.log.  The summary
line carries the suite's check count and wall time; a failing suite's log is
also printed in full at the end.
"""

import argparse
import os
import re
import subprocess
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
WSC_DIR = HERE.parent
ROOT = WSC_DIR.parent
LOG_DIR = WSC_DIR / "build" / "accept"


def make(*targets, jobs):
    return ["make", "-C", str(WSC_DIR), *targets,
            "JOBS={}".format(jobs)]


def jest_command():
    jest = ROOT / "node_modules" / "bin" / "jest"
    if jest.is_file():
        return [str(jest), "test/compiler"]
    return ["npx", "jest", "test/compiler"]


def count_jest(text):
    match = re.search(r"^Tests:\s+(\d+) passed", text, re.MULTILINE)
    return int(match.group(1)) if match else 0


def count_test(text):
    match = re.search(r"(\d+) passed, (\d+) failed", text)
    return int(match.group(1)) + int(match.group(2)) if match else 0


def count_oracle(text):
    match = re.search(r"(\d+) passed, (\d+) failed", text)
    if match:
        return int(match.group(1)) + int(match.group(2))
    return len(re.findall(r"^PASS ", text, re.MULTILINE))


def count_apu(text):
    return len(re.findall(r"^== ", text, re.MULTILINE))


def count_pass(prefix):
    def count(text):
        return len(re.findall(r"^PASS " + re.escape(prefix), text,
                              re.MULTILINE))
    return count


def build_suites(jobs):
    return [
        ("jest", jest_command(), ROOT, count_jest),
        ("test", make("test", jobs=jobs), ROOT, count_test),
        ("gb-oracle", make("gb-oracle", jobs=jobs), ROOT, count_oracle),
        ("apu-oracle", make("apu-oracle", jobs=jobs), ROOT, count_apu),
        ("vertical-visual", make("vertical-visual", jobs=jobs), ROOT,
         count_pass("vertical-visual")),
        ("vertical-switch", make("vertical-switch", jobs=jobs), ROOT,
         count_pass("vertical-switch")),
        ("gb-mode", make("gb-mode", jobs=jobs), ROOT, count_pass("gb-mode")),
        ("reproducible", make("reproducible", jobs=jobs), ROOT,
         count_pass("reproducible")),
    ]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("-j", "--jobs", type=int, default=os.cpu_count() or 1,
                        help="parallel workers for each suite (1 is serial)")
    args = parser.parse_args()
    jobs = max(1, args.jobs)
    LOG_DIR.mkdir(parents=True, exist_ok=True)

    started = time.perf_counter()
    results = []
    failures = []
    for name, command, cwd, count in build_suites(jobs):
        log = LOG_DIR / (name + ".log")
        env = dict(os.environ)
        env.setdefault("LC_ALL", "C")
        began = time.perf_counter()
        with open(log, "w", encoding="utf-8") as handle:
            try:
                proc = subprocess.run(
                    command, cwd=str(cwd), env=env, stdout=handle,
                    stderr=subprocess.STDOUT, text=True)
                status = proc.returncode
            except OSError as exc:
                handle.write("cannot run {}: {}\n".format(command[0], exc))
                status = 127
        elapsed = time.perf_counter() - began
        try:
            text = log.read_text(errors="replace")
        except OSError:
            text = ""
        checks = count(text)
        ok = status == 0
        results.append((name, ok, checks, elapsed, log))
        if not ok:
            failures.append(name)
        print("{} {}: {} checks ({:.2f}s)".format(
            "PASS" if ok else "FAIL", name, checks, elapsed), flush=True)

    total = time.perf_counter() - started
    print("{} passed, {} failed ({:.2f}s total)".format(
        len(results) - len(failures), len(failures), total))

    for name, ok, _checks, _elapsed, log in results:
        if not ok:
            print("\n===== {} (full log {}) =====".format(name, log))
            try:
                print(log.read_text(errors="replace"))
            except OSError as exc:
                print("cannot read {}: {}".format(log, exc))
    return 0 if not failures else 1


if __name__ == "__main__":
    sys.exit(main())
