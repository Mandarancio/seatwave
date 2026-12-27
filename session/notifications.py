"""Seatwave's private SwayNC configuration follows the active panel layouts."""
import json
import subprocess
import sys

import appearance
from displays import save_file


def offsets(layouts, connectors):
    # SwayNC uses one pair of margins for all outputs, including when focus moves.
    sizes = [appearance.margins(appearance.profile(layouts, name)) for name in connectors]
    return (max((top for top, _ in sizes), default=0) + 10,
            max((bottom for _, bottom in sizes), default=0) + 10)


def configuration(top, bottom):
    return {
        "positionX": "right", "positionY": "bottom",
        "control-center-margin-top": top, "control-center-margin-bottom": bottom,
        "control-center-margin-right": 10, "control-center-width": 380,
        "notification-window-width": 380, "fit-to-screen": True,
        "layer-shell-cover-screen": False, "cssPriority": "user",
        "timeout": 6, "timeout-low": 4, "timeout-critical": 0,
        "widgets": ["title", "dnd", "notifications"],
        "widget-config": {
            "title": {"text": "Notifications", "clear-all-button": True, "button-text": "Clear all"},
            "dnd": {"text": "Do Not Disturb"},
            "notifications": {"vexpand": True},
        },
    }


class Notifications:
    def __init__(self, directory):
        self.directory = directory
        self.last = None

    def configure(self, layouts, connectors):
        margins = offsets(layouts, connectors)
        if margins == self.last:
            return
        top, bottom = margins
        config = self.directory / "notifications.json"
        style = self.directory / "notifications.css"
        css = (appearance.BASE / "notifications.css").read_text()
        css += f"\n.floating-notifications {{ margin-top: {top}px; margin-bottom: {bottom}px; }}\n"
        try:
            save_file(config, json.dumps(configuration(top, bottom)))
            save_file(style, css)
            if self.last is None:
                subprocess.Popen(["swaync", "-c", config, "-s", style])
            else:
                subprocess.Popen(["swaync-client", "-R"])
                subprocess.Popen(["swaync-client", "-rs"])
            self.last = margins
        except OSError as error:
            print(f"Notifications unavailable: {error}", file=sys.stderr)
