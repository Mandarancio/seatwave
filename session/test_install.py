"""Check installation entry points without modifying the host or starting River."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class InstallTests(unittest.TestCase):
    def test_dependency_lists(self):
        for distro in ("arch", "fedora", "debian", "ubuntu"):
            with self.subTest(distro=distro):
                packages = subprocess.check_output(
                    [ROOT / "install.sh", "--print-deps", distro], text=True
                ).split()
                self.assertIn("foot", packages)
                self.assertIn("river" if distro in ("arch", "fedora")
                              else "gir1.2-gtk4layershell-1.0", packages)
                self.assertEqual(len(packages), len(set(packages)))

    def test_launcher(self):
        with tempfile.TemporaryDirectory() as home:
            launcher = ROOT / "session/seatwave"
            river = Path(home) / ".local/lib/seatwave/river-package/bin/river"
            river.parent.mkdir(parents=True)
            river.write_text('#!/bin/sh\nif [ "$1" = -version ]; then echo 0.5.2; '
                             'else echo "$XDG_CURRENT_DESKTOP $1 $2"; fi\n')
            river.chmod(0o755)
            env = {"HOME": home, "PATH": os.defpath}
            output = subprocess.check_output([launcher], env=env, text=True)
            self.assertEqual(output.strip(), 'river -c exec "$HOME/.local/lib/seatwave/river-init"')
            classic = Path(home) / "old river"
            classic.write_text("#!/bin/sh\necho 0.3.12\n")
            classic.chmod(0o755)
            env["RIVER_BIN"] = str(classic)
            result = subprocess.run([launcher], env=env, capture_output=True, text=True)
            self.assertNotEqual(result.returncode, 0)
            self.assertIn("0.5", result.stderr)
