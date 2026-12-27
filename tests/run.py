"""Exercise the same C entry point as the WLM on a synthetic host exchange."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import build

SDK = Path(os.environ.get("FENESTRA_SDK", ROOT / "sdk")).resolve()
CASES = ("cycle", "busy", "unavailable", "bad_data", "invalid_event", "stale",
         "stopping", "bad_api", "retry_limit", "close_error")


class StandaloneTests(unittest.TestCase):
    def test_inventory_rejects_mutated_header(self):
        with tempfile.TemporaryDirectory() as temp:
            drift = Path(temp) / "sdk"
            shutil.copytree(SDK, drift)
            (drift / "include/port_grid.h").write_text("/* edited */")
            with self.assertRaisesRegex(ValueError, "port_grid.h"):
                build.check_sdk(drift)

    def test_orientation_package_name_and_entry(self):
        descriptor = json.loads((ROOT / "plugins/orientation/plugin.json").read_bytes())
        self.assertEqual(descriptor["id"], "orient")
        self.assertEqual(descriptor["feature"], "z502.orientation")
        self.assertEqual(descriptor["service"], "camera.video.orientation")
        self.assertEqual(build.entry_source(descriptor), ROOT / "common/list.c")

    def test_missing_orientation_declaration(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "sdk"
            shutil.copytree(SDK, path)
            inventory = path / "SDK-INVENTORY.json"
            spec = json.loads(inventory.read_bytes())
            spec["files"] = [r for r in spec["files"] if r["path"] != "include/port_orientation.h"]
            inventory.write_text(json.dumps(spec))
            with self.assertRaisesRegex(ValueError, "port_orientation.h"):
                build.check_sdk(path)

    def test_inventory_rejects_old_sdk(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp)
            (path / "SDK-INVENTORY.json").write_text('{"schema":"fenestra.sdk/v1","files":[]}')
            with self.assertRaisesRegex(ValueError, "port_grid.h"):
                build.check_sdk(path)


def make_test(directory, case):
    def run_case(self):
        descriptor = json.loads((directory / "plugin.json").read_bytes())
        subprocess.run([str(self.binaries[directory.name]), case, descriptor["service"]],
                       check=True, timeout=10)
    return run_case


class PluginTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        build.check_sdk(SDK)
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        cls.binaries = {}
        for directory in directories:
            descriptor = json.loads((directory / "plugin.json").read_bytes())
            exe = Path(temp.name) / directory.name
            subprocess.run([os.environ.get("CC", "clang"), "-std=c11", "-O2", "-Wall",
                            "-Wextra", "-Werror", "-Wconversion", "-Wshadow",
                            "-I", str(SDK / "include"), str(ROOT / "tests/exchange.c"),
                            str(build.entry_source(descriptor)), str(directory / "module.c"),
                            "-o", str(exe)], check=True)
            cls.binaries[directory.name] = exe


directories = sorted(p.parent for p in (ROOT / "plugins").glob("*/plugin.json"))
for directory in directories:
    extra = ("bad_choice", "off_idle", "wrong_direction", "taken", "reserved",
             "bad_posture", "set_error") if directory.name == "orientation" else ()
    if directory.name == "highlight":
        extra = ("bad_choice", "off_idle", "wrong_offset", "taken", "reserved",
                 "bad_photo", "bad_video", "bad_limit", "set_error")
    for case in CASES + extra:
        setattr(PluginTests, f"test_{directory.name}_{case}", make_test(directory, case))

if __name__ == "__main__":
    unittest.main()
