# Local hardware and display advisory

Run from a checkout on Linux with Python 3.9 or later:

```sh
python3 -B scripts/hardware_advisory.py --use-case streaming --current-fps 120
python3 -B scripts/hardware_advisory.py --refresh-hz 99.65
python3 -B tests/hardware_advisory_test.py
```

This emits a one-shot JSON snapshot to stdout. It reads local kernel data and,
on KDE, queries `kscreen-doctor --json` with a timeout. It does not read Ayaz's
saved settings, launch the game, contact the network or GameMode, persist data,
or change settings. It reports hardware model names and aggregate counts, not
monitor/PCI identifiers, serials, paths, or raw CPU lists. `null` means the
script did not establish the value. Rerun to refresh the snapshot; no daemon
or monitoring loop is involved.

`graphics.frame_rate_limit` is the Graphics > FPS limit > Custom integer;
`performance.host_fps` is the independent Performance > Host FPS limit choice.
Use the suggestion for the control being tested, not both by default. The host
choice minimizes the distance to the active Hz and prefers the lower choice
on ties. KDE higher rates list available modes; the separate same-resolution
subset does not imply support in every HDR/VRR configuration. Multiple active
outputs, other desktops, and missing data require `--refresh-hz`; that form
cannot infer supported modes. `--current-fps` is a positive target to compare,
not a reading of the game. Refresh rates here are nominal mode rates, not VRR
instantaneous rates.

Recommendations are a starting point for a measurement, not optimal settings.
General use, known battery power, and the absence of the inputs needed for a
specific candidate keep `base` (Existing settings). With a visible DRM render node and available CPU affinity,
`--use-case streaming` nominates `share` on AC or when power source is unknown;
verify power separately before measuring. `--use-case competitive` nominates
`play` only on known AC with a render node and at least 120 Hz. These profiles
can select direct Vulkan and are overridden by explicitly saved settings. No
advice auto-selects `max`, a worker count, or a specific CPU mask.

## Follow-up by issue

| Issue | Established capability | Remaining work and acceptance |
| --- | --- | --- |
| #1 | SDL reads real window-display current and supported modes; the script observes a single active KDE output. Fixed custom and host caps are distinct. | Feed the native panel a *raw* SDL capability snapshot, not `window::GetDisplayRefreshCapabilities()` when unthrottled (it may advertise synthetic 240 Hz to Roblox). Refresh it on display/mode change and handle desktop prelaunch, multi-output ambiguity, and missing data; implement and validate GNOME separately. Show both controls and a mailbox explanation without writing either control. Test 60/99.65 modes, fractional refresh, mixed monitors, mode changes, and unknown. |
| #6 | Script reads effective logical CPUs, available physical/SMT/L3 grouping where complete, Linux hybrid sets where exposed, CPU model, visible memory, supported power/temperature inputs and DRM driver/optional VRAM. X3D model is a hint, not a CCD identification. Runtime logs DRM hardware independently, and the host Vulkan adapter already tests some compression features. | Capture sanitized diagnostic fields from the *selected* physical Vulkan device (device name, driver name/version, proven native ETC2/ASTC LDR/BC feature bits and clearly labeled device-local heaps/budget). Keep backend/selection ambiguity and shared-memory vs discrete VRAM explicit. Learn V-Cache CCD only from validated cache/CPU evidence, not an X3D brand alone. Validate hybrid Intel, multi-CCD AMD, NVIDIA, battery/AC and sandbox coverage. Test rule profiles against matched #5 runs before making any broader recommendation. |
| #7 | Runtime requests GameMode via dynamically loaded client. `auto` declines a narrowed affinity mask; explicit `on` accepts pinning. The script reports visible client file and CPU policy warnings without claiming a live session. | On a consented installed-release test, trace the client query/start/end through `org.freedesktop.portal.GameMode` and inspect status, governor/EPP and all thread masks before, after start, after one daemon refresh period and after stop. Check `off`, `auto`, `on`, pre-existing requests and failed release; fail honestly if portal absent or denied. Surface runtime status and the informational power warning in the panel with manual desktop power-mode guidance, no expanded sandbox permissions just for probing. |
| #8 | ETC2 worker detection reads effective affinity and counts supported physical cores in auto; there is no E-core filtering or Ayaz placement. | Do not extend this script into a pinning tool. After agreeing ownership with the separate worker-policy change, prototype opt-in placement only at Ayaz-owned thread entry points, using each original thread mask intersected with a verified topology class; leave empty/unknown masks unchanged. Preserve explicit GameMode `on`; test `off`/`auto`, affinity restoration, cpuset changes, worker mask inheritance and teardown, and never set masks on Roblox/driver-owned threads. On X3D with distinct CCDs, non-X3D multi-CCD Ryzen and hybrid Intel, compare baseline vs targeted class with matched #5 runs. Keep disabled unless stable frame-time benefit beats noise without extra CPU/thermals. |
| #9 | `base`, `share`, `play` and `max` exist; saved overrides win. Update-readiness child exit handling is not a profile-trial journal. | Define four versioned candidate recipes counting `base`, require explicit opt-in and freeze current settings as baseline/LKG. Collect a short baseline on the first opted-in launch, use the machine and use-case advisory to nominate candidates, and bound later exploration to one candidate at a time. Use a local atomic journal under a single-instance lock, label AC/battery/unknown separately, stage a profile overlay without rewriting user settings, and record a pre-launch marker plus child exit status/signal and clean-shutdown acknowledgement. Recover after stale marker, power loss, concurrent starts, user cancellation or signal, distinguish ambiguous interruptions from verified crashes, revert immediately on trial crash and quarantine on the second verified failure. Without measurements require no promotion; compare at least three matched candidate sessions against baseline and surface effect size and confidence interval. Invalidate stale results on coarse local hardware/driver/client/profile-schema change; never send identifiers or change operating-system settings. |

Use [BENCHMARKING.md](BENCHMARKING.md) and #5 for matched builds, scene, cap,
refresh, thermal/power state, GameMode mode and driver. Predeclare the target
metric and meaningful effect; compare session-level paired p95/p99 and CPU/GPU
cost, not individual frame samples as independent observations. Keep an
inconclusive trial when variability or evidence is insufficient.

### Installed Flatpak check (no app launch)

From a checkout, run the advisory through the installed app's shell and keep
its ordinary runtime/permissions. This runs Python, not the game, and gives
no access to the checkout from inside the sandbox:

```sh
flatpak info --show-runtime io.github.Orvii.Ayaz
flatpak run --command=sh io.github.Orvii.Ayaz -c 'exec python3 -B -' \
  < scripts/hardware_advisory.py
```

On the development host, the GNOME 50 runtime shipped with the installed
app contains `libgamemode.so.0`; the client exports the functions Ayaz needs
and contains its Flatpak detection and GameMode portal interface strings.
That is static evidence of a route, not proof that the portal accepted a
request or that affinity/governor restoration works.
