# Optional Gamescope scaling

For a GPU-limited session, you can try rendering to a smaller virtual display
and having Gamescope upscale Ayaz's whole window. This is a host-side helper
for Linux desktops, not an Ayaz graphics option. Normal launches and saved
settings are unchanged. Use the script from a source checkout; it is not
installed in any package or registered as a URL handler.

## Try it from the host

You need a working desktop Gamescope installation with nested Wayland
support and the requested filter. On the host, use `--check` to check flags
and locate the target without launching. `--check` does not test your GPU,
display connection, sandbox socket, or driver.

```sh
./scripts/ayaz-gamescope.sh --render 1280x720 --output 1920x1080 \
  --filter fsr --fullscreen --check --flatpak
```

Remove `--check` to launch the installed **Ayaz Flatpak** (`io.github.Orvii.Ayaz`):

```sh
./scripts/ayaz-gamescope.sh --render 1280x720 --output 1920x1080 \
  --filter fsr --fullscreen --flatpak -- --play
```

For a **native** installation or build, pass its executable path or PATH
name and arguments after `--` (quote paths with spaces):

```sh
./scripts/ayaz-gamescope.sh --render 1600x900 --output 1920x1080 \
  --filter nis --fullscreen --native -- mocktail --play
```

Use `--filter fsr` for AMD FidelityFX Super Resolution 1.0 or `--filter nis`
for NVIDIA Image Scaling. Use a target matching your display's size and
prefer matching render and output aspect ratios; an aspect ratio mismatch
can leave borders. Sizes must be positive, no larger than 8192 on either
axis, and the output must be bigger on both axes. `--fullscreen` is optional;
without it, Gamescope starts in a window. Resizing or going fullscreen can
change the effective output size. The helper requests the lower size for
both the nested display and Ayaz's startup window. Current Ayaz builds also
skip restoring and saving desktop window geometry for this launch. The app
and compositor still control the drawable size, including client HiDPI
behavior and Wayland window negotiation. Older builds may not honor the
temporary window-state override.

Gamescope is always the **host** process. The Flatpak still runs in its
usual sandbox and uses its existing Wayland socket permission; the helper
never installs runtime extensions, changes overrides or grants X11 access.
Avoid forcing the app to an external display or to an incompatible video
driver through inherited environment overrides. If Gamescope or a requested
option is unavailable, the helper stops instead of silently launching Ayaz
unscaled. If the compositor itself fails on your system, check its output
and use your normal Ayaz launch to go back to native presentation.

## Tradeoffs and scope

The old `nightcap-perf` launcher had fullscreen, fixed 1080p Flatpak presets:
720p FSR, 720p NIS and 900p FSR. They did not move into the native Settings
window. This separate helper accepts explicit render/output dimensions and
supports a native executable as well as Flatpak; it does not restore the old
UI or persist a preset. It requires the modern `--filter` interface and does
not guess or substitute a legacy flag.

FSR 1.0 and NIS are spatial upscalers here: they process the whole composed
image, including text and HUD. They are not FSR 2/3, frame generation, an
in-game resolution option, or Ayaz's per-texture upscaling. Rendering fewer
pixels can help on a GPU bottleneck, but compositing has its own cost and may
not improve FPS or latency. Compare FPS, frame times and readability in the
same scene at the same cap before deciding. To disable scaling, just launch
Ayaz normally again.

This does not implement [issue #2](https://github.com/Orvii/ayaz/issues/2):
there are no separate CAS-style sharpening, gamma/black level, saturation,
color-vision presets, or Image Clarity settings. No per-object effects or
game-memory access are involved. This change does not supply measured RX 560
costs.

See the [Gamescope upstream options](https://github.com/ValveSoftware/gamescope#options)
for compositor support, and the [Flatpak command reference](https://docs.flatpak.org/en/latest/flatpak-command-reference.html)
for `flatpak info` and `flatpak run`.

Developer check (uses fakes, launches no game): `bash tests/ayaz_gamescope_test.sh`.
