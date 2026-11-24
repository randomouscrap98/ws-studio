#!/usr/bin/env bash
# Build a product ROM whose scene init script sets a marker variable, waits
# one second, then sets a completion variable. The test harness counts engine
# frames between the two writes, so it exercises the compiler's seconds to
# frames conversion and the real WSC frame rate together.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
wsc="$(cd "$here/../.." && pwd)"
repo="$(cd "$wsc/.." && pwd)"
state="$wsc/build/product/tests/frame-rate-75"
project="$state/project"
scene_id="c39f1a5e-5e2f-4c7e-9a41-2f7b6de1c039"

rm -rf "$project"
mkdir -p "$state"
cp -a "$repo/appData/templates/blank" "$project"

python3 - "$project" "$scene_id" <<'PY'
import json
import sys
from pathlib import Path

project = Path(sys.argv[1])
scene_id = sys.argv[2]

settings_path = project / "project" / "settings.gbsres"
settings = json.loads(settings_path.read_text())
settings["startSceneId"] = scene_id
settings["startX"] = 9
settings["startY"] = 9
settings_path.write_text(json.dumps(settings, indent=2) + "\n")

variables_path = project / "project" / "variables.gbsres"
variables = json.loads(variables_path.read_text())
variables["variables"] = [
    {"id": "0", "name": "Wait Marker", "symbol": "var_wait_marker"},
    {"id": "1", "name": "Wait Done", "symbol": "var_wait_done"},
]
variables_path.write_text(json.dumps(variables, indent=2) + "\n")

scene_dir = project / "project" / "scenes" / "frame_rate"
scene_dir.mkdir(parents=True, exist_ok=True)
scene = {
    "_resourceType": "scene",
    "id": scene_id,
    "_index": 0,
    "type": "TOPDOWN",
    "name": "Frame Rate",
    "symbol": "scene_frame_rate",
    "x": 0,
    "y": 0,
    "width": 20,
    "height": 18,
    "backgroundId": "1e5f9d6a-bdbc-43e6-8c34-22f5bb5dea05",
    "tilesetId": "",
    "colorModeOverride": "none",
    "paletteIds": [],
    "spritePaletteIds": [],
    "autoFadeSpeed": None,
    "script": [
        {
            "id": "c39-marker",
            "command": "EVENT_SET_VALUE",
            "args": {
                "variable": "0",
                "value": {"type": "number", "value": 1},
            },
        },
        {
            "id": "c39-wait",
            "command": "EVENT_WAIT",
            "args": {"time": {"type": "number", "value": 1}},
        },
        {
            "id": "c39-done",
            "command": "EVENT_SET_VALUE",
            "args": {
                "variable": "1",
                "value": {"type": "number", "value": 1},
            },
        },
    ],
    "playerHit1Script": [],
    "playerHit2Script": [],
    "playerHit3Script": [],
    "collisions": "",
}
(scene_dir / "scene.gbsres").write_text(json.dumps(scene, indent=2) + "\n")
PY

WSC_FPS=default "$wsc/tools/build_product.sh" \
    "$project/project.gbsproj" "$state/output.wsc" "$state"
