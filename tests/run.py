"""Exercise the same C entry point as the WLM on a synthetic host exchange,
plus repo governance checks and self-contained per-plugin tests under plugins/*/tests/."""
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
import check_pr
import new_plugin
import validate_plugins

SDK = Path(os.environ.get("FENESTRA_SDK", ROOT / "sdk")).resolve()
SDK_AVAILABLE = (SDK / "SDK-INVENTORY.json").is_file()
CASES = ("cycle", "busy", "unavailable", "bad_data", "invalid_event", "stale",
         "stopping", "bad_api", "retry_limit", "close_error")
PERSIST_CASES = ("persist", "restore", "no_cfg", "corrupt", "short_cfg", "foreign_cfg",
                 "bad_value", "read_close_error", "write_open", "write_short", "write_io",
                 "write_close")
# Plugins without a refresh interval send Off to the service instead of only closing it.
OFF_CASES = ("off_stale", "off_interrupted", "off_refused")
OFF_PLUGINS = ("face_dpad", "grid", "highlight", "iso_double", "language", "lens_info", "orientation", "spaf")


def _clean_host_env():
    env = {k: v for k, v in os.environ.items()
           if k not in ("CPATH", "C_INCLUDE_PATH", "CPLUS_INCLUDE_PATH")}
    if SDK_AVAILABLE:
        env["FENESTRA_SDK"] = str(SDK)
    env["FENESTRA_HOST_CC"] = build.resolve_host_cc()
    return env


def run_plugin_local_tests(plugin_dir: Path, *, sdk: Path | None = None) -> int:
    """Compile/run self-contained test_*.c and test_*.py under plugins/<name>/tests/."""
    tests_dir = plugin_dir / "tests"
    if not tests_dir.is_dir():
        return 0
    host_cc = build.resolve_host_cc()
    env = _clean_host_env()
    executed = 0
    with tempfile.TemporaryDirectory(prefix=f"z502-{plugin_dir.name}-") as temp:
        for c_test in sorted(tests_dir.glob("test_*.c")):
            exe = Path(temp) / c_test.stem
            cmd = [host_cc, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                   "-I", str(plugin_dir)]
            if sdk is not None and (sdk / "include").is_dir():
                cmd.extend(["-I", str(sdk / "include")])
            cmd.extend([str(c_test), "-o", str(exe)])
            subprocess.run(cmd, env=env, check=True, timeout=30)
            subprocess.run([str(exe)], env=env, check=True, timeout=15)
            executed += 1
        for py_test in sorted(tests_dir.glob("test_*.py")):
            subprocess.run([sys.executable, "-B", str(py_test)],
                           cwd=plugin_dir, env=env, check=True, timeout=30)
            executed += 1
    return executed


class GovernanceTests(unittest.TestCase):
    """SDK-independent repository, schema, PR-scope, and scaffold checks."""

    def test_fat83_id_and_custom_menu_metadata(self):
        self.assertEqual(build.validate_package_id("lut"), "lut")
        self.assertEqual(build.validate_package_id("lut_v1"), "lut_v1")
        for bad in ("", "toolongid", "BadCase", "a-b", "a.b"):
            with self.assertRaises(ValueError):
                build.validate_package_id(bad)
        custom = {"id": "lut", "service": "camera.color.lut", "menu": "custom",
                  "extra_services": ["z63.file"]}
        self.assertIsNone(build.entry_source(custom))
        self.assertEqual(build.required_services(custom),
                         ["z63.menu", "camera.color.lut", "z63.file"])
        self.assertEqual(build.required_capabilities(custom), 0x250000)
        shutter = json.loads((ROOT / "plugins/shutter/plugin.json").read_bytes())
        self.assertEqual(shutter["id"], "shuttr")
        self.assertEqual(build.entry_source(shutter), ROOT / "common/wav.c")
        self.assertEqual(build.required_services(shutter),
                         ["z63.menu", "camera.photo.wav_shutter", "z63.file", "card.files"])
        self.assertEqual(build.required_capabilities(shutter), 0x250000)
        ordinary = json.loads((ROOT / "plugins/orientation/plugin.json").read_bytes())
        self.assertEqual(build.required_services(ordinary),
                         ["z63.menu", "camera.video.orientation", "card.files"])
        self.assertEqual(build.required_capabilities(ordinary), 0x250000)

    def test_stack_bytes(self):
        self.assertEqual(build.stack_bytes({}), (32768, 16384))
        self.assertEqual(build.stack_bytes({"native_stack_bytes": 49152, "user_stack_bytes": 4096}), (49152, 4096))
        for bad in ({"native_stack_bytes": 28672}, {"native_stack_bytes": 40000}, {"native_stack_bytes": 1048576},
                    {"user_stack_bytes": 0}, {"user_stack_bytes": 6000}, {"user_stack_bytes": "16384"},
                    {"user_stack_bytes": True}):
            with self.assertRaises(ValueError):
                build.stack_bytes(bad)

    def test_scene_capabilities(self):
        hud = {"service": "camera.display.scene"}
        self.assertEqual(build.required_capabilities(hud), 0x310000)
        self.assertEqual(build.required_capabilities(dict(hud, extra_services=["z63.file"])), 0x350000)
        self.assertEqual(build.required_capabilities({"service": "z63.file",
                         "extra_services": ["camera.display.scene"]}), 0x350000)
        self.assertTrue({"include/port_scene_view.h", "include/fenestra_scene_sdk.h"} <= build.REQUIRED)

    def test_zero_conflict_pr_scope_guard(self):
        ok, _ = check_pr.check_paths(["plugins/color_lut/module.c", "plugins/color_lut/README.md"])
        self.assertTrue(ok)
        ok, msg = check_pr.check_paths(["plugins/color_lut/module.c", "release.json"])
        self.assertFalse(ok)
        self.assertIn("release.json", msg)
        ok, msg = check_pr.check_paths(["plugins/color_lut/module.c", "plugins/grid/module.c"])
        self.assertFalse(ok)
        self.assertIn("multiple", msg)
        ok, _ = check_pr.check_paths(["Makefile", "tools/build.py"], infra=True)
        self.assertTrue(ok)

    def test_validate_plugins_and_release_json_schema(self):
        manifest = validate_plugins.build_release_manifest(ROOT)
        self.assertGreaterEqual(len(manifest["plugins"]), 6)
        release_path = ROOT / "release.json"
        if release_path.is_file():
            actual = json.loads(release_path.read_text(encoding="utf-8"))
            self.assertEqual(actual.get("schema"), "z502.release/v1")
            self.assertIsInstance(actual.get("plugins"), list)

    def test_new_plugin_scaffold_is_valid_and_runs_local_smoke_test(self):
        with tempfile.TemporaryDirectory() as temp:
            out_dir = Path(temp) / "plugins"
            created = new_plugin.scaffold(
                out_dir, name="color_lut", pkg_id="colorlut",
                service="camera.color.lut", menu="list", category="photo",
                maintainer="@tester", with_file_io=True,
            )
            entry = validate_plugins.validate_plugin_dir(created, require_readme=True)
            self.assertEqual(entry["id"], "colorlut")
            self.assertEqual(entry["maintainers"], ["@tester"])
            self.assertEqual(entry["required_services"],
                             ["z63.menu", "camera.color.lut", "z63.file"])
            self.assertEqual(run_plugin_local_tests(created), 1)


@unittest.skipUnless(SDK_AVAILABLE, "standalone Fenestra SDK required (set FENESTRA_SDK)")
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


def make_local_test(directory):
    def run_local(self):
        run_plugin_local_tests(directory, sdk=SDK if SDK_AVAILABLE else None)
    return run_local


@unittest.skipUnless(SDK_AVAILABLE, "standalone Fenestra SDK required (set FENESTRA_SDK)")
class PluginTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        build.check_sdk(SDK)
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        cls.binaries = {}
        host_cc = build.resolve_host_cc()
        clean_env = _clean_host_env()
        for directory in directories:
            descriptor = json.loads((directory / "plugin.json").read_bytes())
            if descriptor.get("menu") in ("custom", "precapture"):
                continue
            harness = "tests/wav_exchange.c" if descriptor.get("menu") == "wav" else "tests/exchange.c"
            exe = Path(temp.name) / directory.name
            srcs = [str(s) for s in build.plugin_sources(directory, descriptor) + build.simd_sources(directory, descriptor)]
            subprocess.run([host_cc, "-std=c11", "-O2", "-Wall",
                            "-Wextra", "-Werror", "-Wconversion", "-Wshadow",
                            "-I", str(SDK / "include"), str(ROOT / harness),
                            *srcs, str(directory / "module.c"),
                            "-o", str(exe)], env=clean_env, check=True)
            cls.binaries[directory.name] = exe


class PluginLocalTests(unittest.TestCase):
    """Auto-discovered per-plugin self-contained tests under plugins/<name>/tests/."""


directories = sorted(p.parent for p in (ROOT / "plugins").glob("*/plugin.json"))
WAV_CASES = ("cycle", "folder_scan", "empty_and_rescan", "paginated_many", "formats_pcm_float",
             "rates", "truncated", "bad_wav", "busy", "unavailable", "publish_refused",
             "query_mismatch", "query_refused", "preview_refused", "invalid_event", "stale",
             "stopping", "bad_api", "retry_limit", "close_error", "volume", "silent_sound",
             "lost_off", "lost_choice", "lost_volume", "lost_silent", "lost_twice", "lost_master_off",
             "cfg_persist", "restore_by_name_hash", "restore_legacy_slot", "restore_with_silent",
             "restore_silent_only", "restore_failure_keeps", "cfg_no_bind", "cfg_corrupt",
             "cfg_short", "cfg_bad_value", "cfg_failure_not_saved", "cfg_read_close_error",
             "cfg_write_open", "cfg_write_short", "cfg_write_io", "cfg_write_close")
for directory in directories:
    descriptor = json.loads((directory / "plugin.json").read_bytes())
    if descriptor.get("menu") not in ("custom", "precapture"):
        extra = ("bad_choice", "off_idle", "wrong_direction", "taken", "reserved",
                 "bad_posture", "set_error") if directory.name == "orientation" else ()
        if directory.name == "highlight":
            extra = ("bad_choice", "off_idle", "wrong_offset", "taken", "reserved",
                     "bad_photo", "bad_video", "bad_limit", "set_error")
        if directory.name in ("shutter", "hud_demo", "rec_beep"):
            cases = WAV_CASES if directory.name == "shutter" else ()
        else:
            cases = CASES + PERSIST_CASES + extra
            if directory.name in OFF_PLUGINS:
                cases += OFF_CASES
        for case in cases:
            setattr(PluginTests, f"test_{directory.name}_{case}", make_test(directory, case))
    if (directory / "tests").is_dir():
        setattr(PluginLocalTests, f"test_{directory.name}_local_tests", make_local_test(directory))


PRECAPTURE_CASES = (
    "cycle", "readback_wins", "set_refused", "off_failed", "busy", "busy_recover",
    "no_service", "open_busy", "unavailable", "bad_status_shapes", "stale_status", "stale_set", "master_switch", "modes",
    "stop_bound", "stop_during_set", "bad_api", "stale_generation", "invalid_event", "bad_choice",
    "cfg_persist", "cfg_restore", "burst_off_failed", "cfg_restore_burst_failed",
)


@unittest.skipUnless(SDK_AVAILABLE, "standalone Fenestra SDK required (set FENESTRA_SDK)")
class PrecaptureExchangeTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        build.check_sdk(SDK)
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        cls.binary = Path(temp.name) / "precapture"
        descriptor = json.loads((ROOT / "plugins/precapture/plugin.json").read_bytes())
        subprocess.run([build.resolve_host_cc(), "-std=c11", "-O2", "-Wall",
                        "-Wextra", "-Werror", "-Wconversion", "-Wshadow",
                        "-I", str(SDK / "include"), str(ROOT / "tests/precapture_exchange.c"),
                        str(build.entry_source(descriptor)), str(ROOT / "plugins/precapture/module.c"),
                        "-o", str(cls.binary)], env=_clean_host_env(), check=True)


def make_precapture_test(case):
    def run_case(self):
        subprocess.run([str(self.binary), case], check=True, timeout=10)
    return run_case


for case in PRECAPTURE_CASES:
    setattr(PrecaptureExchangeTests, f"test_precapture_{case}", make_precapture_test(case))

if __name__ == "__main__":
    unittest.main()
