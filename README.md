<div align="center">
  <img src="https://raw.githubusercontent.com/Orvii/ayaz/main/packaging/io.github.Orvii.Ayaz.svg" alt="Ayaz logo" width="128">
  <h1 style="margin-top: 5px;">
    Ayaz
    <br>
    <a href="https://github.com/Orvii/ayaz/actions/workflows/ci.yml"><img src="https://github.com/Orvii/ayaz/actions/workflows/ci.yml/badge.svg" alt="CI"></a>
    <a href="https://github.com/Orvii/ayaz/stargazers"><img src="https://img.shields.io/github/stars/Orvii/ayaz?style=flat&logo=github" alt="Stars"></a>
    <a href="LICENSE"><img src="https://img.shields.io/badge/license-Apache--2.0-blue.svg" alt="License"></a>
    <a href="https://discord.gg/DbAUG9hBFU"><img alt="Discord" src="https://img.shields.io/badge/dynamic/json?url=https%3A%2F%2Fdiscord.com%2Fapi%2Fv10%2Finvites%2FDbAUG9hBFU%3Fwith_counts%3Dtrue&query=%24.approximate_member_count&label=Discord&logo=discord&logoColor=white&color=5865F2&suffix=%20members"></a>
  </h1>
</div>

Ayaz is Roblox on Linux, tuned for desktop play. It is a Mocktail fork
that keeps up with Roblox updates, with extra bug fixes, custom assets and
more. It runs the Android `x86_64` Roblox client on Linux, including a Linux
userspace hosted by FreeBSD's Linuxulator. It provides the Android ABI and JNI
pieces the client expects, then connects them to SDL3 and Vulkan or OpenGL on
the Linux side.


Ayaz is an independent community project. It is not affiliated with Roblox
Corporation or VinegarHQ and does not distribute the Roblox client.

## About this fork

Ayaz is a fork of [CoderDayton/nightcap](https://github.com/CoderDayton/nightcap)
with extra patches for performance. The program and config paths keep the
`mocktail` name so upstream fixes still apply cleanly. The app ID is
`io.github.Orvii.Ayaz`, so Ayaz and upstream can be installed
side by side.

- **Roblox updates.** New versions work soon after release. The last working
  one is kept if an update fails.
- **More games.** Answers a server check some experiences use, so you can join
  and stay.
- **Login and voice chat.** Captchas finish, and your mic survives updates.
- **Mouse and keyboard.** The PC home screen and side menu, raw mouse input,
  and your own cursor theme.
- **Performance.** Less idle CPU use and faster texture loading.
- **Custom assets.** Cursors, fonts and sounds go in
  `~/.local/share/mocktail/asset_overlay`, same layout as Sober's. Settings >
  Appearance swaps Roblox's fonts for one of yours and sets the arrow, pointer
  and text cursors from any PNG. Settings > Sounds swaps the death, jump and
  other character sounds.
- **Overlays.** FPS, ping, and the server's location when you join.
- **Discord.** Shows the game you're playing.
- **Plugins.** Small JavaScript add-ons, such as a Now Playing panel, each in
  its own sandbox with only the permissions you accept at install. Settings >
  Plugins imports a plugin folder or `.zip`, checks it first, and starts a new
  one from a TypeScript starter.
- **Native launcher and settings.** `mocktail` opens `mocktail_settings`;
  `mocktail --play` starts the player directly. No Rust or Python launcher is
  required. The Performance page includes the former launcher's base, streaming,
  competitive and maximum-FPS profiles, host FPS cap, ETC2 worker count and CPU
  waiting method. Explicit saved settings override profile defaults. Changes
  take effect on the next game launch.

More: [custom textures](textures/README.md) ·
[performance](docs/PERFORMANCE.md) · [FFlags](docs/FFLAGS.md) · [plugins](docs/plugins/README.md) ·
[FAQ](FAQ.md) · [changelog](CHANGELOG.md)

## Install with AppImage

Grab the AppImage from the
[latest release](https://github.com/Orvii/ayaz/releases/latest),
make it executable, and run it:

```bash
chmod +x Ayaz-x86_64.AppImage
./Ayaz-x86_64.AppImage
```

On first run it offers to add Ayaz to your app menu. If you move the
AppImage, run it once from its new place and the entry follows it.

Install one or the other; they replace each other.

## Install with Flatpak

Download `Ayaz-<version>-x86_64.flatpak` and `SHA256SUMS` from the
[releases page](https://github.com/Orvii/ayaz/releases/latest), then run:

```bash
sha256sum --check SHA256SUMS
flatpak install --user ./Ayaz-<version>-x86_64.flatpak
flatpak run io.github.Orvii.Ayaz
```

Replace `<version>` with the downloaded release version. This opens the native
launcher and settings UI included in the Flatpak; no separate Rust/Python
launcher or launcher tarball is needed. Install a newer bundle with the same
command to update. Ayaz is not on Flathub.

## Distribution packages

The package-build workflow can produce DEB, RPM and pacman artifacts. Use only
artifacts actually attached to the release or workflow run; the tag-release
workflow publishes the Flatpak bundle and its checksums. A checksum signature
is included only when release signing is configured.

For a matching package you have downloaded:

```bash
sudo apt install ./ayaz_<version>_amd64.deb
sudo dnf install ./ayaz-<version>-1.fc45.x86_64.rpm
sudo pacman -U ayaz-<version>-1-x86_64.pkg.tar.zst
```

They install `/usr/bin/mocktail`, so they conflict with upstream's `mocktail`
package.

Ayaz is in no other distribution repository.

Or build and install from source using the steps under
[Building](#building).

## How it works

```
Roblox APK -> signature and ABI checks -> Bionic + JNI -> SDL3 + Vulkan/OpenGL
```

The APK is checked before any native code is loaded. It is downloaded on first
launch and is not bundled with Ayaz. The last working copy is kept in case
an update fails.

An interrupted update leaves `.previous_good-recovery.json` or
`.previous_good-recovery.absent` in the payload store. The next update cleans it
up if the installed Roblox is intact, and old versions are kept until then. If it
is not intact, updates stay blocked: check `current.json` and
`previous_good.json` against the saved recovery state, then remove the marker.

<details>
<summary>Screenshots</summary>

![Roblox home in Ayaz](assets/screenshots/flatpak-home.png)

![Roblox gameplay in Ayaz](assets/screenshots/flatpak-gameplay-tower.png)

</details>

## Plugins

Plugins are small JavaScript add-ons that run beside the game, each in its
own sandbox. They can show panels over the game, set your Discord status, or
read Roblox's public APIs, but only what you agreed to when you installed
them.

- **Install one:** Settings > Plugins > Import a plugin, then pick its folder
  or `.zip`.
- **Make your own:** Settings > Plugins > New plugin. That starts one from the
  TypeScript starter and opens its folder.

Docs:

- [Plugin guide](docs/plugins/README.md): installing, permissions, and
  writing your first plugin.
- [API reference](docs/plugins/reference.md): every call, event and
  `plugin.json` field.
- [HUD panels](docs/plugins/panels.md): drawing over the game.
- [TypeScript starter](docs/plugins/examples/typescript-starter/README.md)
  and the [Now Playing example](docs/plugins/examples/now-playing/README.md).

## FFlag overrides

Put a JSON object in `$XDG_CONFIG_HOME/mocktail/fflags.json` (usually
`~/.config/mocktail/fflags.json`). Ayaz applies it on the next launch.
[docs/FFLAGS.md](docs/FFLAGS.md) lists recommended flags, ones to avoid, and
which flags Ayaz sets itself.
**Advanced → FFlag overrides** in the [settings window](#settings) edits
this file: each known flag says what it does, like more FPS or less video
memory, and what it costs. Flags can be
turned off without deleting them, and sets of flags are kept as presets in
`fflags-presets.json` beside it. **Edit as Text** edits the file by hand, and
does not save text that Ayaz could not load.

PC profiles use the legacy Charts page by default to avoid the blank screen
caused by `Color3` errors in the newer SDUI page. An explicit
`FFlagLuaAppChartsAppPage` override takes precedence over this default.

PC profiles also set `FIntFlyoutTestVariantRollout12` to `2`, which shows the
desktop side panel menu. An explicit override takes precedence.

Ayaz leaves dynamic resolution to the client by default. An existing explicit
user override is not removed. See [host performance profiles](docs/host-performance.md).

```json
{
  "FFlagExample": "True",
  "DFIntExample": "120"
}
```

## Settings

Open the settings window from the app menu: right-click Ayaz and pick
Settings. Or run:

```sh
mocktail --settings
```

With the Flatpak, run
`flatpak run io.github.Orvii.Ayaz --settings`. To open it with a
key, bind that command to a keyboard shortcut in your desktop's settings. If
Settings is missing from the menu right after you install, log out and back
in.

The window edits `~/.config/mocktail/config.yaml`. It keeps your comments
and layout, saves each change at once, and does not save a value Ayaz
could not start with. The overlay settings apply at once, even in game.
Other changes apply the next time Ayaz starts. If Ayaz is open, the
window offers to restart it, except in the Flatpak.

You can also edit the file by hand. Useful options:

- `graphics.frame_rate_limit: display` to unlock FPS to your monitor's rate.
- `graphics.vsync: off` for the lowest lag, at the cost of tearing.
- `vr.frame_rate_limit` sets the cap in VR. It defaults to `unlimited`, and the
  headset shows the newest frame at each refresh; use `-1` for Roblox's 60 FPS
  cap, or the headset's refresh rate to skip frames it never shows.
- `graphics.backend: opengl` if Vulkan does not work on your GPU.

### Ayaz performance controls

- **Performance profile:** existing settings, streaming / low CPU, competitive,
  or maximum FPS. Individually saved settings override profile defaults.
- **Host FPS cap:** off, or 30–240 FPS from the offered values. This limits
  presentation independently of Roblox's graphics FPS setting.
- **Texture workers:** automatic or 1–8 ETC2 conversion threads.
- **Texture quality:** profile default, decoded texture quality, or memory-saving
  compression. Explicit graphics settings take precedence.
- **Adaptive texture workers and ETC2 Wave32:** optional experiments, off by
  default. Wave32 affects only the compatibility layer's own decoder;
  unsupported and XR-managed devices keep driver defaults.
- **Local developer telemetry:** explicit opt-in to bounded local performance
  logs, never uploads. See [telemetry](docs/developer-telemetry.md) and
  [Wave32](docs/ayaz-wave32.md).
- **CPU waiting method:** automatic, sleep, TPAUSE, MWAITX, or active spinning.
  Empty configuration and base/competitive profiles preserve CPU/governor-aware
  selection. Streaming/maximum profiles default to sleep; explicit values take
  precedence. Streaming/competitive/maximum profiles use small-texture factor 1
  unless overridden in the environment.

These changes take effect on the next game launch. The old launcher's
measurement history, Discord A/B reports and gamescope scaling panel have not
been ported to the native UI. Archived logos and illustrations are in
[`assets/ayaz/art/`](assets/ayaz/art/); old launcher screenshots in
[`assets/ayaz/screenshots/`](assets/ayaz/screenshots/) are historical references,
not previews of the current UI.

## Shared developer tests

Run `./scripts/test-ci.sh --suite contracts` or `./scripts/test-ci.sh --suite native`
from a checkout with initialized submodules. GitHub Actions uses the same
Docker test entry point. See [CI testing](docs/ci-testing.md) for low-resource
settings, GPU checks, logs, and environment comparison.

## Building

CI uses Ninja with both VR-enabled and VR-disabled configurations and builds
`mocktail_settings` with the player. Rust, Cargo and PySide6 are not build
requirements. Full C++ and integration test results come from CI.

Linux `x86_64` is supported. Experimental FreeBSD 15.1 Linuxulator support has
been tested with an `x86_64` Fedora 44 userspace. On FreeBSD, Ayaz runs
inside Linuxulator; it is not a native FreeBSD binary. Building requires CMake
3.20+, Git, pkg-config, LLD, binutils, a C++17 compiler, SDL 3.4+, SDL3_ttf,
Vulkan, EGL, libplacebo, fontconfig, libcurl, OpenSSL, libelf, libyaml, libpng,
minizip, Capstone 5, utf8proc, nlohmann/json, GTK4, libadwaita 1.6+, and
WebKitGTK 6.0. FFmpeg's libavcodec is optional: without it, in-game video
stays black. libsecret is optional: without it, `auth.use_libsecret` has no
effect and the sign-in stays in a private file.

See the [FreeBSD Guide](packaging/freebsd/README.md) for setup and launch instructions.

<details>
<summary>Ubuntu 26.04+</summary>

```bash
sudo apt update
sudo apt install build-essential cmake git ninja-build pkg-config lld \
  libsdl3-dev libsdl3-ttf-dev libcurl4-openssl-dev libssl-dev \
  nlohmann-json3-dev libyaml-dev libpng-dev libelf-dev libminizip-dev \
  libcapstone-dev libgtk-4-dev libadwaita-1-dev libwebkitgtk-6.0-dev \
  libsecret-1-dev \
  libutf8proc-dev libfontconfig1-dev libegl-dev libvulkan-dev \
  libplacebo-dev libavcodec-dev zlib1g-dev
```

</details>

<details>
<summary>Arch Linux</summary>

```bash
sudo pacman -S --needed base-devel cmake git ninja pkgconf lld sdl3 sdl3_ttf \
  curl openssl nlohmann-json libyaml libpng libelf minizip capstone gtk4 \
  libadwaita libsecret webkitgtk-6.0 libutf8proc fontconfig libglvnd \
  libplacebo ffmpeg vulkan-headers vulkan-icd-loader zlib
```

</details>

<details>
<summary>Fedora 44+</summary>

```bash
sudo dnf install gcc-c++ cmake git ninja-build pkgconf-pkg-config lld \
  SDL3-devel SDL3_ttf-devel libcurl-devel openssl-devel \
  nlohmann-json-devel libyaml-devel libpng-devel elfutils-libelf-devel \
  minizip-ng-compat-devel \
  capstone-devel gtk4-devel libadwaita-devel webkitgtk6.0-devel libsecret-devel \
  utf8proc-devel fontconfig-devel libglvnd-devel vulkan-headers \
  vulkan-loader-devel libplacebo-devel ffmpeg-free-devel zlib-ng-compat-devel
```

</details>

```bash
git clone --recurse-submodules https://github.com/Orvii/ayaz.git
cd ayaz
make build
./build/mocktail
```

To install it for your user, with an app menu entry and Roblox link handling:

```bash
make install PREFIX=~/.local
```

Use `sudo make install` instead to install system-wide under `/usr`. To make
Roblox website links open the build tree copy without installing, run
`make register-url-handler`.

To build and install the Flatpak from source, install `flatpak-builder` and run
`make flatpak`. It builds with 2 parallel jobs to keep memory use low. Pass
`FLATPAK_JOBS=N` to `make flatpak`, or set `MOCKTAIL_FLATPAK_JOBS=N` for
`scripts/build_flatpak.sh`, to change that. To build without installing, run
`make flatpak-build`; the result stays in `build-flatpak/`.

To run the same checks as CI before each commit and push, install
[lefthook](https://github.com/evilmartians/lefthook) and run once:

```bash
lefthook install
```
## License

[Apache License 2.0](LICENSE). Third-party components keep their own licenses.

## Support

Support this fork by giving it a star or with:

<a href='https://ko-fi.com/U7U01WTJF9' target='_blank'><img height='36' style='border:0px;height:36px;' src='https://storage.ko-fi.com/cdn/kofi2.png?v=6' border='0' alt='Buy Me a Coffee at ko-fi.com' /></a>

LTC: `LdABR2ELRYrUESWZWrEk1uNx38gHHMuHUU`

Support the upstream project:

- USDT (TON): `UQCi6Yzcc9cOctoij6n_r1K90-OdVxAT0D_xo2UzGKkQaJDY`
- USDT (TRC20): `TNPMG9Vig2xiuo2r1QqnXRChPH7Vu28Jmx`
