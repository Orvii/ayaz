# Migration to the native launcher

Ayaz used to ship a separate launcher, `nightcap-perf`, written in Rust with a
PySide6 window. The native window, `mocktail_settings`, replaces it. This page
lists what moved, what did not, and what to do with an old install.

## Ported

| Old launcher | Now |
| --- | --- |
| Standard, Streaming, Competitive and Maximum FPS profiles | Settings > Performance > Performance profile (`performance.profile`: `base`, `share`, `play`, `max`) |
| Fixed FPS profile and FPS target | `performance.host_fps`, usable with any profile |
| Texture workers | `performance.texture_workers` |
| Anti-aliasing and grass options | Settings > Advanced > FFlag overrides |
| Starting the game, signing in and opening the player's settings | The launcher window, or `mocktail --play` and `mocktail --settings` |
| Frame recording | `mocktail --play --profile FILE`, summarized by `scripts/summarize_profile_trace.py` |
| Present-thread trace data | `AYAZ_HOST_PROFILE=1` with `--profile` |
| Decoder benchmark | `tests/benchmarks/decoder_bench.cc` and `scripts/ayaz_core_benchmark.sh` |

### Changes in behavior

- Profiles are saved in `config.yaml` and apply until changed. The old launcher
  passed them as environment variables for one launch. Settings saved there
  override the profile, and environment variables override both.
- The old launcher turned the FPS overlay on in every profile except Maximum
  FPS. The native profiles leave it at your own setting, and Maximum FPS turns
  it off.
- The old launcher left the frame rate limit to Roblox in every profile. The
  native profiles use your saved `graphics.frame_rate_limit`.

## Not ported

These features are missing from this migration. Whether any of them must
return before a release is a maintainer decision that this page does not make.

| Old feature | What you can do now |
| --- | --- |
| Measurements page and measurement history | Keep the trace files and compare them with `summarize_profile_trace.py` |
| Guided Discord sharing A/B test and its CPU, GPU and VRAM report | Record both runs by hand; see [AYAZ_OLCUM.md](AYAZ_OLCUM.md) |
| Present-thread report | Open the trace in [ui.perfetto.dev](https://ui.perfetto.dev) |
| Automatic profile, chosen from CPU count, OpenH264 and VRAM | Choose Streaming / low CPU on a machine with four or fewer logical CPUs or 4 GiB of VRAM or less |
| Gamescope presets | None built in; try the optional [host helper](gamescope-scaling.md) |
| Profile import and export | Copy `config.yaml` and `fflags.json` |
| Compatibility profile, which started upstream Nightcap | Install and run upstream Nightcap separately |
| Importing upstream Nightcap's settings and Roblox client | Copy `config.yaml` by hand and sign in again |
| Package install and removal page | `flatpak install` and `flatpak uninstall`, as described in the [README](../README.md#install-with-flatpak) |
| Turkish launcher text | The native window is in English |

## Moving from the old launcher

1. Close the game and the old launcher.
2. From the unpacked old release archive, run `./install.sh --remove`. This
   removes the launcher and leaves the Flatpak and its data.
3. Install the new bundle as described in the
   [README](../README.md#install-with-flatpak). The app ID is unchanged, so
   settings and the sign-in stay in `~/.var/app/io.github.Orvii.Ayaz`.
4. Choose your profile again under Settings > Performance. Old profile choices
   and exports are not read.

The old measurement history stays in `~/.local/state/ayaz/history.jsonl` until
you delete it.

## Historical references

`nightcap-perf` commands in old release notes, issues and benchmark results
describe the removed launcher and no longer run. The recorded results in
[ayaz-core-next.md](ayaz-core-next.md) come from that period, including its
launcher test counts. Old artwork and screenshots are kept in
[`assets/ayaz/`](../assets/ayaz/README.md).
