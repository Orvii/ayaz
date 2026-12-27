#!/usr/bin/env python3
"""Report local Linux hardware and suggest an Ayaz comparison, without tuning."""

import argparse
import json
import math
import os
from pathlib import Path
import re
import subprocess


# Performance > Host FPS limit (non-Off choices). Graphics > FPS limit is
# separate and accepts a Custom integer instead of this fixed choice list.
HOST_FPS = (30, 45, 50, 60, 75, 90, 100, 120, 144, 165, 240)
REFRESH_TOLERANCE_HZ = 0.5  # Ignore fractional mode rounding in warnings.
CPU_ROOT = "sys/devices/system/cpu"
PROFILE_NAMES = {"base": "Existing settings", "share": "Streaming / low CPU",
                 "play": "Competitive / VSync off"}


def read(path):
    try:
        return path.read_text(encoding="utf-8").strip()
    except (OSError, UnicodeError):
        return ""


def positive(value):
    return int(value) if re.fullmatch(r"[1-9][0-9]{0,17}", value) else None


def cpu_list(value):
    result = set()
    for item in value.split(","):
        if not re.fullmatch(r"[0-9]{1,5}(?:-[0-9]{1,5})?", item):
            return None
        first, _, last = item.partition("-")
        start, end = int(first), int(last or first)
        if not start <= end <= 65535:
            return None
        result.update(range(start, end + 1))
    return frozenset(result)


def cpu_groups(root, allowed, relative_path):
    groups = {}
    for cpu in allowed:
        members = cpu_list(read(root / CPU_ROOT / f"cpu{cpu}" / relative_path))
        if not members or cpu not in members:
            return None
        groups[cpu] = members & allowed
    # Treat contradictory records (hotplug, partial virtual topology) as missing.
    if any(groups[member] != group for group in set(groups.values()) for member in group):
        return None
    return set(groups.values())


def hybrid_counts(root, allowed):
    for base in ("sys/devices", "sys/bus/event_source/devices"):
        p_cores = cpu_list(read(root / base / "cpu_core/cpus"))
        e_cores = cpu_list(read(root / base / "cpu_atom/cpus"))
        if p_cores and e_cores and not p_cores & e_cores and allowed <= p_cores | e_cores:
            return {"performance_logical": len(p_cores & allowed),
                    "efficiency_logical": len(e_cores & allowed)}
    return None


def cpu_summary(root, allowed):
    # Match only the human-readable model field, not flags or hardware IDs.
    model = re.search(r"^model name\s*:[ \t]*([ -~]{1,160})$",
                      read(root / "proc/cpuinfo"), re.MULTILINE)
    model = model[1].strip() if model else None
    siblings = cpu_groups(root, allowed, "topology/thread_siblings_list")
    l3 = None
    if allowed and all(read(root / CPU_ROOT / f"cpu{cpu}/cache/index3/level") == "3"
                       for cpu in allowed):
        l3 = cpu_groups(root, allowed, "cache/index3/shared_cpu_list")
    return {"model": model, "allowed_logical": len(allowed) or None,
            "allowed_physical": len(siblings) if siblings else None,
            "allowed_smt_siblings": any(len(group) > 1 for group in siblings) if siblings else None,
            "allowed_l3_group_sizes": sorted(map(len, l3)) if l3 else None,
            "intel_hybrid": hybrid_counts(root, allowed) if allowed else None,
            "x3d_model_hint": bool(re.search(r"\bAMD\b.*\b\d+X3D\b", model)) if model else None,
            "v_cache_ccd": None}


def power_summary(root):
    supplies = root / "sys/class/power_supply"
    mains = [read(s / "online") for s in supplies.glob("*") if read(s / "type") == "Mains"]
    batteries = [read(s / "status") for s in supplies.glob("*")
                 if read(s / "type") == "Battery" and read(s / "present") != "0"
                 and read(s / "scope") != "Device"]
    source = "ac" if "1" in mains else "battery" if "Discharging" in batteries else None
    policies = [p for p in (root / CPU_ROOT / "cpufreq").glob("policy*") if p.is_dir()]
    profiles = {}
    for name, filename in (("governor", "scaling_governor"), ("epp", "energy_performance_preference")):
        raw = [read(p / filename) for p in policies]
        values = [v for v in raw if re.fullmatch(r"[a-z0-9_-]{1,32}", v)]
        profiles[name] = sorted(set(values)) or None
        profiles[name + "_complete"] = bool(values) and len(values) == len(raw)
    temps = []
    for sensor in (root / "sys/class/hwmon").glob("hwmon*"):
        if read(sensor / "name") not in ("coretemp", "k10temp", "zenpower"):
            continue
        for label in sensor.glob("temp*_label"):
            if re.fullmatch(r"Package id [0-9]+|Tdie", read(label)):
                raw = read(label.with_name(label.name.removesuffix("_label") + "_input"))
                if re.fullmatch(r"-?[0-9]{1,6}", raw) and -50000 <= int(raw) <= 150000:
                    temps.append(int(raw) / 1000)
    return {"source": source, **profiles, "cpu_package_temperature_c": max(temps, default=None)}


def gpu_summary(root):
    nodes = sorted((root / "sys/class/drm").glob("renderD[0-9]*"))
    devices = []
    for node in nodes:
        if not re.fullmatch(r"renderD[0-9]+", node.name):
            continue
        device = node / "device"
        try:
            driver = (device / "driver").readlink().name
        except OSError:
            driver = None
        vram = positive(read(device / "mem_info_vram_total"))
        devices.append({"kernel_driver": driver if driver and re.fullmatch(r"[a-z0-9_-]+", driver) else None,
                        "sysfs_vram_mib": vram // (1024 * 1024) if vram else None})
    # A DRM node does not identify the device selected by Ayaz's Vulkan loader.
    return {"drm_render_devices": devices or None, "ayaz_vulkan_device": None,
            "vulkan_driver_version": None, "native_texture_compression": None}


def gamemode_summary(root, flatpak):
    locations = ("app/lib", "app/lib64", "usr/lib", "usr/lib64", "lib", "lib64", "usr/local/lib")
    client = any(p.is_file() for location in locations
                 for pattern in ("libgamemode.so*", "*/libgamemode.so*")
                 for p in (root / location).glob(pattern)
                 if p.name in ("libgamemode.so.0", "libgamemode.so"))
    return {"sandbox": "flatpak" if flatpak else None,
            "client_file_seen": True if client else None, "session_status": None}


def rate(value):
    return float(value) if type(value) in (int, float) and 1 <= value <= 1000 else None


def mode_size(mode):
    size = mode.get("size")
    if not isinstance(size, dict):
        return None
    width, height = size.get("width"), size.get("height")
    if all(type(edge) is int and edge > 0 for edge in (width, height)):
        return (width, height)
    return None


def kde_display(config):
    outputs = config.get("outputs") if isinstance(config, dict) else None
    if not isinstance(outputs, list) or any(not isinstance(out, dict)
                                            or type(out.get("connected")) is not bool
                                            or ("enabled" in out and type(out["enabled"]) is not bool)
                                            for out in outputs):
        return None
    active = [out for out in outputs if out.get("connected") is True
              and out.get("enabled") is not False]
    # The desktop cannot identify the game window's output if several are active.
    if len(active) != 1:
        return None
    output = active[0]
    modes = output.get("modes")
    mode_id = output.get("currentModeId")
    if not isinstance(modes, list) or not isinstance(mode_id, str) or not mode_id:
        return None
    modes = [mode for mode in modes if isinstance(mode, dict)]
    current = [mode for mode in modes if mode.get("id") == mode_id]
    if len(current) != 1 or (hz := rate(current[0].get("refreshRate"))) is None:
        return None
    size = mode_size(current[0])
    higher = [(freq, mode_size(mode)) for mode in modes
              if (freq := rate(mode.get("refreshRate"))) is not None
              and freq > hz + REFRESH_TOLERANCE_HZ]
    return {"source": "kde-single-active-output", "active_hz": hz,
            "higher_supported_hz": sorted({round(freq, 3) for freq, _ in higher}),
            "higher_same_resolution_hz": sorted({round(freq, 3) for freq, dimensions in higher
                                                 if dimensions == size}) if size else None}


def detect_display(manual):
    if manual is not None:
        return {"source": "user-supplied", "active_hz": manual,
                "higher_supported_hz": None, "higher_same_resolution_hz": None}
    if "kde" in os.environ.get("XDG_CURRENT_DESKTOP", "").lower().split(":"):
        try:
            result = subprocess.run(["kscreen-doctor", "--json"], capture_output=True,
                                    check=True, timeout=3)
            display = kde_display(json.loads(result.stdout))
            if display:
                return display
        except (OSError, ValueError, subprocess.SubprocessError):
            pass
    return {"source": None, "active_hz": None, "higher_supported_hz": None,
            "higher_same_resolution_hz": None}


def advise(display, cpu, gpu, power, current_fps, use_case):
    hz = display["active_hz"]
    fixed = min(HOST_FPS, key=lambda fps: abs(fps - hz)) if hz else None
    notes = ["Advice only. Saved overrides take precedence; compare matched frame times before keeping changes."]
    if hz and current_fps and current_fps > hz + REFRESH_TOLERANCE_HZ:
        notes.append("Above refresh, mailbox may show a newer frame with less latency, but extra frames can be discarded before scanout, using CPU/GPU time needed for capture or sharing.")
    if any(v != "performance" for key in ("governor", "epp") for v in power[key] or []):
        notes.append("A visible CPU policy is not set to performance. If available, compare your desktop's Performance power mode on AC; verify governor/EPP again. This snapshot is not the in-game policy.")
    profile = "base"
    reason = "Keep a measured baseline; hardware alone does not establish the winning profile."
    if power["source"] == "battery":
        reason = "On battery: keep Existing settings and measure separately from AC."
    elif use_case == "streaming" and gpu["drm_render_devices"] and cpu["allowed_logical"]:
        profile, reason = "share", "Streaming comparison only: this preset defaults to direct Vulkan, automatic VSync and sleeping CPU wait."
    elif use_case == "competitive" and power["source"] == "ac" and hz and hz >= 120 and gpu["drm_render_devices"]:
        profile, reason = "play", "High-refresh AC comparison only: this preset defaults to direct Vulkan and VSync off; check tearing and latency."
    return {"profile": {"key": "performance.profile", "value": profile,
                        "label": PROFILE_NAMES[profile], "reason": reason},
            "fixed_fps": {"graphics.frame_rate_limit": max(1, math.floor(hz + .5)) if hz else None,
                          "performance.host_fps": fixed}, "notes": notes}


def snapshot(root, allowed, display, current_fps=None, use_case="general"):
    cpu = cpu_summary(root, allowed)
    gpu = gpu_summary(root)
    power = power_summary(root)
    mem = re.search(r"^MemTotal:[ \t]+([0-9]+)[ \t]+kB$", read(root / "proc/meminfo"), re.MULTILINE)
    return {"cpu": cpu, "gpu": gpu, "power": power, "display": display,
            "ram_visible_mib": int(mem[1]) // 1024 if mem else None,
            "gamemode": gamemode_summary(root, (root / ".flatpak-info").is_file()),
            "advice": advise(display, cpu, gpu, power, current_fps, use_case)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--refresh-hz", type=float, help="manually specify the active game display's refresh")
    parser.add_argument("--current-fps", type=int, help="chosen FPS target to compare with refresh")
    parser.add_argument("--use-case", choices=("general", "streaming", "competitive"), default="general")
    args = parser.parse_args()
    if args.refresh_hz is not None and rate(args.refresh_hz) is None:
        parser.error("--refresh-hz must be between 1 and 1000")
    if args.current_fps is not None and not 1 <= args.current_fps <= 2147483647:
        parser.error("--current-fps must be a positive native FPS target")
    try:
        allowed = frozenset(os.sched_getaffinity(0))
    except (AttributeError, OSError):
        allowed = frozenset()
    print(json.dumps(snapshot(Path("/"), allowed, detect_display(args.refresh_hz),
                              args.current_fps, args.use_case), indent=2, allow_nan=False))


if __name__ == "__main__":
    main()
