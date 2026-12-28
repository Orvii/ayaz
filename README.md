<div align="center">
  <img src="packaging/io.github.Orvii.Ayaz.svg" alt="Ayaz logo" width="104">
  <h1>Ayaz</h1>
  <p><strong>Roblox on Linux, with controls built for the desktop.</strong></p>
  <p>
    <a href="https://github.com/Orvii/ayaz/actions/workflows/ci.yml"><img src="https://github.com/Orvii/ayaz/actions/workflows/ci.yml/badge.svg" alt="CI status"></a>
    <a href="LICENSE"><img src="https://img.shields.io/badge/license-Apache--2.0-blue.svg" alt="Apache License 2.0"></a>
  </p>
  <p><a href="#quick-start">Quick start</a> · <a href="#settings">Settings</a> · <a href="#guides">Guides</a></p>
</div>

Ayaz runs the Android `x86_64` Roblox player on Linux through a compatibility
layer. Its native launcher brings playback and settings together, with desktop
mouse and keyboard controls, a performance panel, and options for making the
client feel at home on your desktop.

**Status:** Ayaz is under active development. There is no public Ayaz binary
release yet; [build from source](#building) to try it. Roblox updates and
hardware differences can affect compatibility. Ayaz is an independent
community project, not affiliated with Roblox Corporation or VinegarHQ. It does
not bundle or distribute the Roblox client.

## What you can do

- **Play with desktop controls.** Use the desktop home and side menus, optional
  raw mouse input, and your own cursor theme. The launcher and settings are
  built with the player; no separate Rust or Python launcher is needed.
- **Tune the player.** Choose a performance profile, set an independent host
  FPS cap on Vulkan, or adjust texture quality, ETC2 workers and CPU waiting.
  Use the FPS, ping and server location overlays to see what's happening in game.
- **Make it yours.** Swap cursors, fonts, sounds and textures, share your
  current game through Discord Rich Presence, or add a permission-scoped
  [plugin](#plugins).

## Quick start

Use an `x86_64` Linux desktop with a working Vulkan or OpenGL driver. Install
the [dependencies for your distribution](#building), then run:

```sh
git clone --recurse-submodules https://github.com/Orvii/ayaz.git
cd ayaz
make build
./build/mocktail
```

Choose **Play** in the launcher. On first use, Ayaz downloads and checks the
Roblox client before loading it. If Vulkan does not work on your GPU, try
**OpenGL** in Settings or set `graphics.backend: opengl`.

### Install with Flatpak

Ayaz is not on Flathub. You can [build and install a Flatpak locally](#building-a-flatpak).
The [release workflow](.github/workflows/release.yml) is configured to publish
an `x86_64` Flatpak bundle and `SHA256SUMS` to
[GitHub Releases](https://github.com/Orvii/ayaz/releases) for version tags;
it does not publish AppImage, DEB, RPM, or pacman packages.

When a bundle is available, download it and `SHA256SUMS` from the same release
into the same directory. From there, run the following, replacing `VERSION`
with the version in the downloaded filename:

```sh
sha256sum --check SHA256SUMS && flatpak install --user ./Ayaz-VERSION-x86_64.flatpak
flatpak run io.github.Orvii.Ayaz
```

Install a newer bundle the same way to update. The workflow includes a checksum
signature only when release signing is configured. To uninstall the app without
removing its data, run `flatpak uninstall --user io.github.Orvii.Ayaz`.

## Settings

Open **Settings** from the launcher or the Ayaz app-menu shortcut, or run
`mocktail --settings` (`./build/mocktail --settings` from a build tree).
For Flatpak, run `flatpak run io.github.Orvii.Ayaz --settings`. Use
`mocktail --play` to start the player without opening the launcher.

Settings are stored in `~/.config/mocktail/config.yaml` for a typical native
installation, or in `~/.var/app/io.github.Orvii.Ayaz/config/mocktail/config.yaml`
for Flatpak. Overlay changes apply while playing; most other changes take
effect the next time the game starts.

- **Graphics:** `graphics.frame_rate_limit: display` uses your display's refresh
  rate as the cap. `graphics.vsync: off` can reduce latency at the risk of tearing.
- **Performance:** Start with **Existing settings**, **Streaming / low CPU**,
  **Competitive / VSync off**, or **Maximum FPS**. Saved setting values override
  profile defaults. The **Host FPS limit** does not apply to OpenGL. Adaptive
  texture workers are off by default. Ayaz leaves its GPU ETC2 decoder at the
  driver's default subgroup size unless you explicitly request Wave32;
  see [host performance controls](docs/host-performance.md) and the
  [Wave32 notes](docs/ayaz-wave32.md). [Developer telemetry](docs/developer-telemetry.md)
  is opt-in and local only.
- **Appearance and sounds:** Import PNG cursors, a font, or character sounds
  through Settings. The runtime uses a Sober-style `asset_overlay` directory,
  usually `~/.local/share/mocktail/asset_overlay` for a native install.

### FFlag overrides

Use **Advanced → FFlag overrides** to edit `fflags.json`, save presets, or turn
an override off without deleting it. The file lives beside `config.yaml`;
changes take effect on the next launch. Desktop profiles set defaults for the
legacy Charts page and side menu, but explicit overrides win. Ayaz leaves
dynamic resolution to the client unless you override it. See the
[FFlags guide](docs/FFLAGS.md) for the file format and caveats.

## Plugins

JavaScript plugins run alongside the game with capabilities you approve during
installation. To install one, open **Settings → Plugins → Import a plugin** and
pick its folder or ZIP. Use **New plugin** to start from the TypeScript template.
Only install plugins from sources you trust.

[Plugin guide](docs/plugins/README.md) · [API reference](docs/plugins/reference.md) ·
[HUD panels](docs/plugins/panels.md) ·
[TypeScript starter](docs/plugins/examples/typescript-starter/README.md) ·
[Now Playing example](docs/plugins/examples/now-playing/README.md)

## Experimental VR

OpenXR support is experimental and opt-in. A native Linux build with the OpenXR
SDK and SMAA submodules initialized enables VR by default at build time; desktop
play remains the default at launch. With a compatible headset and a running
OpenXR runtime, run `./build/mocktail --vr` or enable the **Play VR** button in
Settings. See the [VR guide](docs/VR.md) for runtime setup and settings.

## Guides

| If you want to… | Start here |
| --- | --- |
| Troubleshoot controls, graphics, or Discord | [FAQ](FAQ.md) |
| Change textures or tune performance | [Texture overrides](textures/README.md) · [Performance guide](docs/PERFORMANCE.md) · [Host performance controls](docs/host-performance.md) |
| Measure a change | [Benchmarking](docs/BENCHMARKING.md) · [In-game measurement guide](docs/AYAZ_OLCUM.md) |
| Move from the old Rust/Python launcher | [Native launcher migration](docs/native-launcher-migration.md) |
| Run on FreeBSD | [Experimental Linuxulator notes](packaging/freebsd/README.md) — Ayaz runs in a Linux userspace, not as a native FreeBSD application. Use an Ayaz build, not Nightcap's AppImage. |
| Check what changed | [Changelog](CHANGELOG.md), including inherited Nightcap history |

The old launcher's measurement history, guided Discord A/B reports, and
Gamescope scaling panel were not ported to the native UI. Old
[artwork](assets/ayaz/art/) and [launcher screenshots](assets/ayaz/screenshots/)
are kept as historical references.

## Roblox compatibility watch

A daily GitHub Actions workflow, `Roblox compatibility watch`, compares the
supported Roblox version in `config/roblox_compatibility.json` with upstream
Nightcap's catalog and with the version the APK provider publishes. The run
fails when a newer version exists or a source cannot be read. It has read-only
access, downloads no APK and changes no code.

To run the provider check yourself (needs Python's `requests`):

```bash
python3 scripts/check_payload_source_drift.py --check-latest
```

A new compatibility profile is added only after signature verification, native
CI and a test in a real game.

## Building

Builds use CMake 3.20+, Git, Make, pkg-config, LLD, binutils, and a C++17
compiler. Install the development packages for SDL 3.4+, SDL3_ttf, Vulkan,
EGL, libplacebo, fontconfig, libcurl, OpenSSL, libelf, libyaml, libpng, minizip,
Capstone 5, utf8proc, nlohmann/json, GTK4, libadwaita 1.6+, and WebKitGTK 6.0.
FFmpeg's libavcodec/libavutil are optional; in-game video is unavailable
without them. libsecret is optional; without it sign-in credentials use the
private file store instead.

<details>
<summary>Ubuntu 26.04+</summary>

```sh
sudo apt update
sudo apt install build-essential cmake git ninja-build pkg-config lld \
  libsdl3-dev libsdl3-ttf-dev libcurl4-openssl-dev libssl-dev \
  nlohmann-json3-dev libyaml-dev libpng-dev libelf-dev libminizip-dev \
  libcapstone-dev libgtk-4-dev libadwaita-1-dev libwebkitgtk-6.0-dev \
  libsecret-1-dev libutf8proc-dev libfontconfig1-dev libegl-dev libvulkan-dev \
  libplacebo-dev libavcodec-dev zlib1g-dev meson patch libshaderc-dev python3-jinja2
```

</details>

<details>
<summary>Arch Linux</summary>

```sh
sudo pacman -S --needed base-devel cmake git ninja pkgconf lld sdl3 sdl3_ttf \
  curl openssl nlohmann-json libyaml libpng libelf minizip capstone gtk4 \
  libadwaita libsecret webkitgtk-6.0 libutf8proc fontconfig libglvnd \
  libplacebo ffmpeg vulkan-headers vulkan-icd-loader zlib meson patch shaderc python-jinja
```

</details>

<details>
<summary>Fedora 44+</summary>

```sh
sudo dnf install gcc-c++ make cmake git ninja-build pkgconf-pkg-config lld \
  SDL3-devel SDL3_ttf-devel libcurl-devel openssl-devel \
  nlohmann-json-devel libyaml-devel libpng-devel elfutils-libelf-devel \
  minizip-ng-compat-devel capstone-devel gtk4-devel libadwaita-devel \
  webkitgtk6.0-devel libsecret-devel utf8proc-devel fontconfig-devel \
  libglvnd-devel vulkan-headers vulkan-loader-devel libplacebo-devel \
  ffmpeg-free-devel zlib-ng-compat-devel meson patch shaderc-devel python3-jinja2
```

</details>

### Patched Vulkan dependency

The Vulkan adapter and its overlay tests use the same libplacebo 7.387.0
dependency with the upstream
[legacy stage-mask fix](https://github.com/haasn/libplacebo/commit/3e24c5082d54b364c895f8a79766b6b947603435).
The release alone lacks this fix: when synchronization2 is unavailable,
its legacy barrier path can pass empty stage masks to `vkCmdPipelineBarrier`.
The [backport](third_party/patches/libplacebo-legacy-stage-mask.patch) substitutes
`TOP_OF_PIPE` for an empty source stage and `BOTTOM_OF_PIPE` for an empty
destination stage. It keeps the pinned release instead of tracking upstream
development. CMake's private build verifies the source archive and the patched
file's input and output hashes, including repeated patch steps.

[ORV-6's original validation record](https://linear.app/orvii/issue/ORV-6/investigate-haswell-vulkan-device-loss-28#comment-25a1d7e0)
reported ten `srcStageMask-03937` and ten `dstStageMask-03937` events at
`922da788a25d` on 27 December 2026: Pentium G3260 / Haswell GT1, Arch Linux,
Mesa 26.3.3, Clang 23.1.7 Release, libplacebo 7.387.0 and core Vulkan
Validation Layers 1.4.370.0, with synchronization validation off.
The [next recorded session](https://linear.app/orvii/issue/ORV-6/investigate-haswell-vulkan-device-loss-28#comment-426e6a12)
at `a20f9d7b3e36` still reported three source-stage and ten destination-stage
events, motivating this backport. The
[patched follow-up](https://linear.app/orvii/issue/ORV-6/investigate-haswell-vulkan-device-loss-28#comment-4f79a228)
at `aaae3b468bfa` resolved the private `libplacebo.so.387` and reported no
`03937` events, but image-layout errors and a GPU reset remained. These are
historical diagnostic sessions, not matched stability or performance tests;
the backport does not establish prevention of the Haswell hang.

| Build path | Dependency and packaging impact |
| --- | --- |
| Native CMake and Arch | Build the SHA-256-pinned source privately with Meson, patch, shaderc, Python (Jinja2) and Vulkan loader development files. The Arch recipe adds Meson, patch and python-jinja build requirements and a shaderc runtime dependency; its existing libplacebo package dependencies remain. |
| Flatpak | Build libplacebo 7.387.0 with the same patch in the application prefix, then pass `-DMOCKTAIL_LIBPLACEBO_USE_PATCHED_SYSTEM=ON` to Ayaz. |
| Nix | Fetch the pinned archives through Nix, supply libplacebo with `-DMOCKTAIL_LIBPLACEBO_ARCHIVE=...`, and use CMake's private patched build instead of the Nix system libplacebo input. |

The Vulkan-Headers gitlink and dependency manifest pin
`b32b336a4e540ca06c830c48deee337b6f5bca20`. Flatpak and Nix use hash-pinned
archives of that same revision; the private build uses its headers and registry.
Offline native builds can pass
`-DMOCKTAIL_LIBPLACEBO_ARCHIVE=/absolute/path/to/archive.tar.gz` with the
same pinned archive. Patched-system mode checks the exact release number;
the packager must separately verify the backport. Cross compilation requires
that verified library in the target sysroot and patched-system mode enabled.

The private dependency is built inside the build directory without replacing
host packages. On install, CMake places `libplacebo.so*` beside the Vulkan
adapter under `${CMAKE_INSTALL_LIBDIR}/mocktail`, with an adapter `$ORIGIN`
RPATH. It also installs the upstream archive and patch under
`${CMAKE_INSTALL_DATADIR}/mocktail/sources`, and the upstream license as
`${CMAKE_INSTALL_DATADIR}/mocktail/licenses/libplacebo.txt`.
Patched-system mode skips these private-library install rules. Mesa remains
a host driver. See the [CMake dependency setup](cmake/MocktailLibplacebo.cmake)
and [patch verification](cmake/ApplyLibplaceboPatch.cmake).

Before release, build and install the Flatpak, Nix and Arch packages, verify
that the adapter actually loads the patched library, and inspect each artifact
for the required source, patch, licenses and notices. Native CI does not prove
these package-install or redistribution checks; independent review and the
remaining Haswell hardware checks are still required.

Follow the [quick start](#quick-start) to build the player and its settings
window. To install the build for your user with an app-menu entry and support
for Roblox links, run `make install PREFIX="$HOME/.local"`. Make sure
`$HOME/.local/bin` is on your `PATH`. Use `sudo make install` for a system-wide
installation under `/usr`, or `make register-url-handler` to handle Roblox links
with the build tree copy without installing it.

### Building a Flatpak

Install Flatpak and `flatpak-builder`, and configure Flathub as a user remote
for the runtime and SDK. The manifest builds from the local `main` branch,
as cloned in the [quick start](#quick-start). From that checkout, run:

```sh
make flatpak
flatpak run io.github.Orvii.Ayaz
```

Use `make flatpak-build` to build without installing the app; output stays in
`build-flatpak/`. The default is two parallel jobs. To change it, pass
`FLATPAK_JOBS=N` to `make` (for example, `make flatpak FLATPAK_JOBS=4`).

## About this fork

Ayaz is a fork of [Nightcap](https://github.com/CoderDayton/nightcap), which
in turn is a fork of [Mocktail](https://github.com/komaruworld/mocktail).
Thanks to the contributors to both projects. Ayaz builds on their compatibility
work with its own desktop assets, settings, and performance experiments.
The executable and native configuration paths retain `mocktail` for upstream
compatibility. Flatpak uses the distinct app ID `io.github.Orvii.Ayaz`.

### How it works

Ayaz checks the APK's signature and ABI before loading its native code. It
provides the Android interfaces the client expects, including Bionic and JNI,
and connects them to Linux through SDL3 and Vulkan or OpenGL. The updater
keeps track of a previous working payload. After an interrupted update, the
next update checks the installed copy before cleaning up the recovery state;
if it cannot validate the copy, updates stay blocked. Use `make payload-status`
from a native checkout to inspect the current and previous-good payloads before
attempting recovery.

## Contributing and support

[Open an issue](https://github.com/Orvii/ayaz/issues) for an Ayaz bug or feature
request. If Ayaz is useful to you, consider starring the repository.

See [Contributing](CONTRIBUTING.md) and [CI testing](docs/ci-testing.md) before
submitting changes. GitHub Actions uses the same Docker test entry point as
local contributors and checks native builds with VR both enabled and disabled.

## License

Ayaz is released under the [Apache License 2.0](LICENSE). Third-party
components retain their own licenses.
