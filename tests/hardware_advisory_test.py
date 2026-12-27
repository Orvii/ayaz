"""Offline fixtures for the local hardware advisory."""

import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "scripts"))
import hardware_advisory as advisory  # noqa: E402


def mode(mode_id, rate, width=1920, height=1080):
    return {"id": mode_id, "size": {"width": width, "height": height}, "refreshRate": rate}


def output(**overrides):
    return {"connected": True, "enabled": True, "currentModeId": "current",
            "id": 778899, "name": "PRIVATE-CONNECTOR", "iccProfilePath": "/private/test.icc",
            "modes": [mode("current", 60.0), mode("higher", 99.65), mode("clone", 99.65),
                      mode("near", 60.01), mode("smaller", 120, 1280, 720),
                      mode("broken", float("nan"))], **overrides}


class HardwareAdvisoryTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.display = advisory.kde_display({"outputs": [output()]})

    def put(self, path, value):
        file = self.root / path
        file.parent.mkdir(parents=True, exist_ok=True)
        file.write_text(f"{value}\n", encoding="utf-8")

    def test_display_recommends_native_targets_and_filters_resolution(self):
        report = advisory.snapshot(self.root, frozenset(), self.display, 120)
        self.assertEqual(self.display["higher_same_resolution_hz"], [99.65])
        self.assertEqual(self.display["higher_supported_hz"], [99.65, 120.0])
        self.assertEqual(report["advice"]["fixed_fps"], {
            "graphics.frame_rate_limit": 60, "performance.host_fps": 60})
        self.assertTrue(any("mailbox" in note for note in report["advice"]["notes"]))
        self.assertNotIn("PRIVATE", json.dumps(report))

    def test_fractional_custom_and_host_fps_are_independent(self):
        display = advisory.detect_display(99.65)
        report = advisory.snapshot(self.root, frozenset(), display, 100)
        self.assertEqual(report["advice"]["fixed_fps"], {
            "graphics.frame_rate_limit": 100, "performance.host_fps": 100})
        self.assertFalse(any("mailbox" in note for note in report["advice"]["notes"]))
        report = advisory.snapshot(self.root, frozenset(), advisory.detect_display(85.4))
        self.assertEqual(report["advice"]["fixed_fps"], {
            "graphics.frame_rate_limit": 85, "performance.host_fps": 90})
        report = advisory.snapshot(self.root, frozenset(), advisory.detect_display(67.5))
        self.assertEqual(report["advice"]["fixed_fps"]["performance.host_fps"], 60)

    def test_missing_ambiguous_and_malformed_kde_data_are_not_guessed(self):
        for outputs in ([output(), output()], [output(currentModeId="stale")],
                        [output(modes=[mode("current", True)])], [], [None],
                        [output(), output(connected=None)], [output(enabled="true")]):
            with self.subTest(outputs=outputs):
                self.assertIsNone(advisory.kde_display({"outputs": outputs}))
        self.assertIsNotNone(advisory.kde_display({"outputs": [output(), output(enabled=False)]}))
        for failure in (FileNotFoundError(), subprocess.TimeoutExpired("kscreen-doctor", 3),
                        subprocess.CalledProcessError(1, "kscreen-doctor")):
            with patch.dict(advisory.os.environ, {"XDG_CURRENT_DESKTOP": "KDE"}), \
                 patch.object(advisory.subprocess, "run", side_effect=failure):
                self.assertIsNone(advisory.detect_display(None)["active_hz"])
        with patch.dict(advisory.os.environ, {"XDG_CURRENT_DESKTOP": "GNOME"}), \
             patch.object(advisory.subprocess, "run") as run:
            self.assertIsNone(advisory.detect_display(None)["active_hz"])
            run.assert_not_called()

    def test_topology_is_affinity_scoped_without_exporting_cpu_lists(self):
        base = advisory.CPU_ROOT
        for cpu in (0, 1, 3):
            self.put(f"{base}/cpu{cpu}/topology/thread_siblings_list", "0-1" if cpu < 2 else "3")
            self.put(f"{base}/cpu{cpu}/cache/index3/level", 3)
            self.put(f"{base}/cpu{cpu}/cache/index3/shared_cpu_list", "0-2" if cpu < 2 else "3-4")
        self.put("sys/bus/event_source/devices/cpu_core/cpus", "0-2")
        self.put("sys/bus/event_source/devices/cpu_atom/cpus", "3-4")
        self.put("proc/cpuinfo", "model name : Intel Fixture\nSerial : PRIVATE_FIXTURE")
        result = advisory.cpu_summary(self.root, frozenset((0, 1, 3)))
        self.assertEqual((result["allowed_logical"], result["allowed_physical"]), (3, 2))
        self.assertTrue(result["allowed_smt_siblings"])
        self.assertEqual(result["allowed_l3_group_sizes"], [1, 2])
        self.assertEqual(result["intel_hybrid"], {"performance_logical": 2, "efficiency_logical": 1})
        self.assertNotIn("PRIVATE", json.dumps(result))
        self.put(f"{base}/cpu3/cache/index3/shared_cpu_list", "1,3")
        self.assertIsNone(advisory.cpu_summary(self.root, frozenset((0, 1, 3)))["allowed_l3_group_sizes"])
        for malformed in ("", "1-", "2-1", "1,,5", "1-65536"):
            self.assertIsNone(advisory.cpu_list(malformed))

    def test_contradictory_sibling_view_cannot_look_complete(self):
        for cpu, siblings in enumerate(("0-1", "2", "2")):
            self.put(f"{advisory.CPU_ROOT}/cpu{cpu}/topology/thread_siblings_list", siblings)
        self.assertIsNone(advisory.cpu_summary(self.root, frozenset(range(3)))["allowed_physical"])

    def test_battery_power_and_unavailable_probes(self):
        self.put("proc/cpuinfo", "model name : AMD Ryzen 7 7800X3D")
        self.put("proc/meminfo", "MemTotal: 8388608 kB")
        self.put("sys/class/power_supply/BAT0/type", "Battery")
        self.put("sys/class/power_supply/BAT0/status", "Discharging")
        self.put("sys/class/power_supply/AC/type", "Mains")
        self.put("sys/class/power_supply/AC/online", 0)
        self.put(f"{advisory.CPU_ROOT}/cpufreq/policy0/scaling_governor", "performance")
        self.put(f"{advisory.CPU_ROOT}/cpufreq/policy0/energy_performance_preference", "balance_power")
        self.put(f"{advisory.CPU_ROOT}/cpufreq/policy1/scaling_governor", "performance")
        self.put("sys/class/hwmon/hwmon0/name", "k10temp")
        self.put("sys/class/hwmon/hwmon0/temp1_label", "Tctl")
        self.put("sys/class/hwmon/hwmon0/temp1_input", 56000)
        self.put("sys/class/hwmon/hwmon0/temp2_label", "Tdie")
        self.put("sys/class/hwmon/hwmon0/temp2_input", 46000)
        self.put("sys/class/drm/renderD128/device/mem_info_vram_total", 4294967296)
        (self.root / "sys/class/drm/renderD128/device/driver").symlink_to("/sys/drivers/amdgpu")
        self.put(".flatpak-info", "[Application]\nname=PRIVATE_FIXTURE")
        self.put("usr/lib/x86_64-linux-gnu/libgamemode.so.0", "fixture only")
        report = advisory.snapshot(self.root, frozenset((0,)), self.display, use_case="streaming")
        self.assertEqual(report["advice"]["profile"]["value"], "base")
        self.assertEqual(report["ram_visible_mib"], 8192)
        self.assertTrue(report["cpu"]["x3d_model_hint"])
        self.assertIsNone(report["cpu"]["v_cache_ccd"])
        self.assertIsNone(report["cpu"]["allowed_physical"])
        self.assertEqual(report["power"]["cpu_package_temperature_c"], 46.0)
        self.assertFalse(report["power"]["epp_complete"])
        self.assertTrue(any("desktop's Performance" in note for note in report["advice"]["notes"]))
        self.assertEqual(report["gpu"]["drm_render_devices"], [{"kernel_driver": "amdgpu", "sysfs_vram_mib": 4096}])
        self.assertIsNone(report["gpu"]["ayaz_vulkan_device"])
        self.assertEqual(report["gamemode"], {"sandbox": "flatpak", "client_file_seen": True, "session_status": None})
        self.assertNotIn("PRIVATE", json.dumps(report))

        self.put("sys/class/power_supply/AC/online", 1)
        for use_case, refresh, profile in (("streaming", 60, "share"), ("competitive", 144, "play"),
                                           ("general", 144, "base"), ("competitive", 60, "base")):
            report = advisory.snapshot(self.root, frozenset((0,)), advisory.detect_display(refresh), use_case=use_case)
            self.assertEqual(report["advice"]["profile"]["value"], profile)

    def test_native_choice_contract(self):
        source = (REPO / "src/ui/settings_model.cc").read_text(encoding="utf-8")
        host = source.split('{"performance.host_fps",', 1)[1].split('{"performance.texture_workers",', 1)[0]
        self.assertEqual(advisory.HOST_FPS, tuple(map(int, re.findall(r'\{"(\d+)", "\d+ FPS"\}', host))))
        for value, label in advisory.PROFILE_NAMES.items():
            self.assertIn(f'{{"{value}", "{label}"}}', source)

    def test_cli_accepts_manual_display_and_rejects_invalid_input(self):
        command = [sys.executable, "-B", str(REPO / "scripts/hardware_advisory.py")]
        output = subprocess.check_output([*command, "--refresh-hz", "59.94", "--current-fps", "120"])
        self.assertEqual(json.loads(output)["display"]["source"], "user-supplied")
        for args in (("--refresh-hz", "nan"), ("--refresh-hz", "-1"), ("--current-fps", "0")):
            result = subprocess.run([*command, *args], capture_output=True)
            self.assertEqual(result.returncode, 2)
            self.assertFalse(result.stdout)


if __name__ == "__main__":
    unittest.main()
