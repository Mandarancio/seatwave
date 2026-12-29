"""Test the screenshot command with isolated capture and clipboard clients."""
from pathlib import Path
import subprocess
import tempfile
import unittest


class TestScreenshot(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.home = Path(directory.name)
        self.command("xdg-user-dir", 'echo "$HOME/My Pictures"')
        self.command("notify-send", "exit 0")
        self.command("slurp", "echo '-400,10 300x200'")
        self.command("grim", 'printf "%s\\n" "$@"')
        self.command("wl-copy", 'echo "$@" >args; cat >clipboard')

    def command(self, name, script):
        path = self.home / name
        path.write_text("#!/bin/sh\n" + script + "\n")
        path.chmod(0o700)

    def capture(self, mode):
        return subprocess.run([Path(__file__).with_name("seatwave-screenshot").resolve(), mode, "seat-b"],
                              cwd=self.home, env={"HOME": str(self.home), "PATH": f"{self.home}:/usr/bin"},
                              text=True, capture_output=True)

    def test_region_and_clipboard(self):
        result = self.capture("region")
        self.assertEqual(result.returncode, 0, result.stderr)
        path = Path(result.stdout.strip())
        self.assertEqual(path.parent, self.home / "My Pictures/Screenshots")
        self.assertEqual(path.stat().st_mode & 0o777, 0o600)
        self.assertEqual(path.read_text().splitlines(), ["-g", "-400,10 300x200", "-"])
        self.assertEqual(path.read_bytes(), (self.home / "clipboard").read_bytes())
        self.assertEqual((self.home / "args").read_text().strip(), "--type image/png --seat seat-b")

    def test_cancel_and_failure(self):
        self.command("slurp", "exit 1")
        self.assertEqual(self.capture("region").returncode, 0)
        self.command("grim", "echo partial; exit 1")
        self.assertNotEqual(self.capture("full").returncode, 0)
        self.assertFalse(list(self.home.rglob("*.png")))
        self.assertFalse((self.home / "clipboard").exists())

    def test_clipboard_failure_keeps_file(self):
        self.command("wl-copy", "exit 1")
        result = self.capture("full")
        self.assertEqual(result.returncode, 0)
        self.assertEqual(Path(result.stdout.strip()).read_text(), "-\n")


if __name__ == "__main__":
    unittest.main()
