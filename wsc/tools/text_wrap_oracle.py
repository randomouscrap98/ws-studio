#!/usr/bin/env python3
"""Dump the C38 dialogue's engine line breaks for the editor wrap test.

The JSON contains the oracle's per-character widths and the visible lines at
26 and 16 columns.  The jest test in test/compiler/wsc/textWrap.test.ts runs
this script when the WSC export exists and compares the shared TypeScript
wrap function against it.
"""

import argparse
import json
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import boot_oracle  # noqa: E402
import text_oracle  # noqa: E402

DEFAULT_EXPORT = HERE.parent / "build" / "export"

# Same text as wsc/gamerom/src/script_c38_dialogue.s.  VM_LOAD_TEXT formats
# the %d with VAR_QUEST10 = 32767 before the layout opcode wraps it.
DIALOGUE = (
    b"\x01\x01The ancient chest contains %d shiny gold pieces"
    b"\x0ainside it."
)
DIALOGUE_VALUES = (32767,)


def width_table(font, text):
    widths = {}
    for ch in text:
        code = ord(ch)
        letter = font.recode[code & font.mask] \
            if (font.attr & text_oracle.FONT_RECODE) else code
        widths[ch] = font.widths[letter]
    return widths


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--export", default=str(DEFAULT_EXPORT))
    parser.add_argument("--columns", default="26,16")
    args = parser.parse_args(argv)

    columns = [int(value) for value in args.columns.split(",") if value]
    try:
        export = boot_oracle.ExportData(args.export)
        font = text_oracle.Font(export)
        data = text_oracle.format_text(DIALOGUE, DIALOGUE_VALUES)
        text = bytes(byte for byte in data if byte >= 0x20 or byte == 0x0A)
        text = text.decode("latin-1")
        lines = {
            str(column): text_oracle.wrap_lines(data, font, column * 8)
            for column in columns
        }
        print(json.dumps({
            "text": text,
            "widths": width_table(font, text),
            "lines": lines,
        }))
        return 0
    except (boot_oracle.OracleError, OSError, KeyError, ValueError) as exc:
        print("text_wrap_oracle: {}".format(exc), file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
