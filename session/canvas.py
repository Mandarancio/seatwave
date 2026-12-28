"""Transient River output zoom. Saved display profiles are never written here."""
from copy import deepcopy
import math

import displays


def logical_size(head):
    # River quantizes output scale to fractional-scale protocol units.
    return displays.size(dict(head, scale=round(head["scale"] * 120) / 120))


def layout(original, factors):
    """Keep the gaps between outputs when logical output sizes change."""
    heads = deepcopy(original)
    enabled = [name for name, head in heads.items() if head["enabled"]]
    for name in enabled:
        head = heads[name]
        factor = factors.get(name, 1)
        if factor != 1:
            # Wayland output-management sends scale as 24.8 fixed point.
            head["scale"] = max(0.25, min(8, round(head["scale"] * factor * 256) / 256))
    for axis, key in enumerate(("x", "y")):
        for name in sorted(enabled, key=lambda n: original[n][key]):
            start = original[name][key]
            candidates = []
            for other in enabled:
                prior = original[other]
                gap = start - prior[key] - logical_size(prior)[axis]
                if gap >= 0:
                    moved = heads[other]
                    candidates.append((moved[key] + logical_size(moved)[axis], gap))
            if candidates:
                heads[name][key] = max(edge for edge, _ in candidates) + min(gap for _, gap in candidates)
    displays.validate({name: dict(h, scale=round(h["scale"] * 120) / 120)
                       for name, h in heads.items() if h["enabled"]})
    return heads


def topology(heads):
    return {name: (h["mode"], h["transform"]) for name, h in heads.items() if h["enabled"]}


class Zoom:
    def __init__(self):
        self.base = self.applied = None
        self.requested = {}

    def update(self, views):
        factors = {name: view["scale"] for name, view in views.items()
                   if not math.isclose(view["scale"], 1, abs_tol=0.001)}
        if factors == self.requested:
            return
        current = displays.read()
        base = self.base or current
        # River can still report an intermediate scale or rounded position
        # while processing an earlier request. Neither is a new baseline.
        active = topology(current)
        if self.applied is not None and active != self.applied:
            # Preserve the baseline on surviving displays after a disconnect.
            # Do not undo a user's explicit changes to a display.
            base = deepcopy(current)
            for name, state in active.items():
                if self.applied.get(name) == state:
                    base[name].update({k: self.base[name][k] for k in ("x", "y", "scale")})
            if not set(active).issubset(self.applied):
                # A new connector may occupy an old position. Reverse only
                # our own scale changes using the current monitor arrangement.
                undo = {name: base[name]["scale"] / current[name]["scale"] for name in active}
                base = layout(current, undo)
        target = layout(base, factors)
        args = []
        for name, head in target.items():
            if not head["enabled"]:
                continue
            old = current[name]
            resetting = name in self.requested and name not in factors
            if resetting or (old["x"], old["y"], old["scale"]) != (head["x"], head["y"], head["scale"]):
                args.extend(["--output", name, "--scale", str(head["scale"]),
                             "--pos", f'{head["x"]},{head["y"]}'])
        if args:
            displays.run(*args)
        self.base = base if factors else None
        self.applied = topology(target) if factors else None
        self.requested = factors
