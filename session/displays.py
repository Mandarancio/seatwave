"""Read and apply River display settings in logical pixels via wlr-randr."""
import json
import os
from pathlib import Path
import subprocess
import tempfile

CONFIG = Path(os.getenv("XDG_CONFIG_HOME", Path.home() / ".config")) / "river"
PROFILE = CONFIG / "outputs.json"
TRANSFORMS = ["normal", "90", "180", "270", "flipped", "flipped-90", "flipped-180", "flipped-270"]


def save_file(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.NamedTemporaryFile(mode="w", dir=path.parent, delete=False) as tmp:
        tmp.write(data)
    Path(tmp.name).replace(path)


def run(*args):
    result = subprocess.run(["wlr-randr", *args], capture_output=True, text=True, timeout=5)
    if result.returncode:
        raise ValueError(result.stderr.strip() or "River rejected the display configuration.")
    return result.stdout


def mode_id(mode):
    size = f"{mode['width']}x{mode['height']}"
    hz = mode.get("refresh", 0)
    if hz > 1000:
        hz /= 1000
    return size + (f"@{hz:.3f}Hz" if hz else "")


def read():
    outputs = {}
    for head in json.loads(run("--json")):
        modes = head.get("modes", [])
        if not modes:
            raise ValueError(f"No modes reported for {head['name']}.")
        selected = next((m for m in modes if m["current"]), None)
        if not selected:
            selected = next((m for m in modes if m["preferred"]), modes[0])
        pos = head.get("position") or {}
        outputs[head["name"]] = dict(enabled=head["enabled"], x=pos.get("x", 0),
                                     y=pos.get("y", 0), scale=head.get("scale") or 1,
                                     transform=head.get("transform") or "normal",
                                     mode=mode_id(selected),
                                     modes=list(dict.fromkeys(map(mode_id, modes))))
    if not outputs:
        raise ValueError("No displays reported by River.")
    return outputs


def size(head):
    w, h = map(int, head["mode"].split("@")[0].split("x"))
    if head["transform"].endswith(("90", "270")):
        w, h = h, w
    return round(w / head["scale"]), round(h / head["scale"])


def arrange(outputs, columns):
    x = y = row_height = count = 0
    for head in outputs.values():
        if not head["enabled"]:
            continue
        if count == columns:
            x, y, row_height, count = 0, y + row_height, 0, 0
        head["x"], head["y"] = x, y
        w, h = size(head)
        x += w
        row_height = max(row_height, h)
        count += 1


def validate(outputs):
    rects = []
    for name, head in outputs.items():
        if not head["enabled"]:
            continue
        if head["mode"] not in head["modes"] or head["transform"] not in TRANSFORMS:
            raise ValueError(f"Unsupported mode or rotation on {name}.")
        if not 0.25 <= head["scale"] <= 8:
            raise ValueError(f"Invalid scale on {name}.")
        w, h = size(head)
        x, y = head["x"], head["y"]
        for left, top, right, bottom, other in rects:
            if x < right and x+w > left and y < bottom and y+h > top:
                raise ValueError(f"{name} overlaps {other}. Drag them apart or choose a preset.")
        rects.append((x, y, x+w, y+h, name))
    if not rects:
        raise ValueError("Keep at least one display enabled.")


def apply(outputs):
    validate(outputs)
    args = []
    for name, head in outputs.items():
        args.extend(["--output", name])
        if not head["enabled"]:
            args.append("--off")
            continue
        args.append("--on")
        # Nested outputs advertise a current size with no selectable refresh.
        if len(head["modes"]) > 1 or "@" in head["mode"]:
            args.extend(["--mode", head["mode"]])
        args.extend(["--pos", f"{head['x']},{head['y']}", "--scale", str(head["scale"]),
                     "--transform", head["transform"]])
    run("--dryrun", *args)
    run(*args)


def profile(outputs):
    return {name: {k: v for k, v in head.items() if k != "modes"}
            for name, head in outputs.items()}


def restore(outputs, saved):
    """Overlay saved connectors and place newly connected screens to the right."""
    right = 0
    for name, head in outputs.items():
        if name not in saved:
            continue
        settings = saved[name]
        if isinstance(settings, list):  # Original connector: [x, y] format.
            settings = dict(x=settings[0], y=settings[1], enabled=True)
        for key in ("x", "y", "mode", "enabled", "transform", "scale"):
            if key in settings:
                head[key] = settings[key]
        if head["enabled"]:
            right = max(right, head["x"] + size(head)[0])
    for name, head in outputs.items():
        if name not in saved and head["enabled"]:
            head["x"], head["y"] = right, 0
            right += size(head)[0]
    validate(outputs)
    return outputs
