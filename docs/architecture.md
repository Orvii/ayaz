# Architecture map

This guide gives contributors starting points for tracing the native player. It
shows the main paths rather than every platform, error, or headless branch. For
build instructions and dependencies, see the [README](../README.md#building).

## Components

| Area | Starting points | Responsibility |
| --- | --- | --- |
| Application and runtime | [`main`](../src/main.cc), [`src/runtime/`](../src/runtime/), [`include/runtime/`](../include/runtime/) | Command-line routing, configuration, process ownership, and launch coordination. |
| Android compatibility | [`src/legacy/`](../src/legacy/), [`src/jnivm/`](../src/jnivm/), [`src/linker/`](../src/linker/), [`src/libc_shim/`](../src/libc_shim/), [`src/compat/`](../src/compat/) | Guest runtime, JNI classes, native library loading, and compatibility interfaces. |
| Window and graphics | [`src/window/`](../src/window/), [`src/platform/`](../src/platform/), [`src/graphics/`](../src/graphics/) | SDL windows and events, platform event conversion, and graphics bridges. |
| Audio and VR | [`src/audio/`](../src/audio/), [`src/vr/`](../src/vr/) | Audio output and optional OpenXR integration. |
| Desktop services | [`src/ui/`](../src/ui/), [`src/services/`](../src/services/), [`src/webview/`](../src/webview/), [`src/update/`](../src/update/) | Settings, services, webview helper, and updater. |
| Plugins | [`src/plugins/`](../src/plugins/) | Plugin host and helper process; see the [plugin guide](plugins/README.md). |
| Build and tests | [`CMakeLists.txt`](../CMakeLists.txt), [`cmake/`](../cmake/), [`stubs/`](../stubs/), [`tests/`](../tests/) | Build targets, platform configuration, guest stubs, and tests. |

The `mocktail` executable links the legacy runtime and other application
components. The legacy runtime in turn links JNI, runtime, input, services,
window, graphics, and audio components; see the target definitions in
[`CMakeLists.txt`](../CMakeLists.txt). These are link dependencies, not a
statement that every component runs on every launch.

## Startup and shutdown

1. [`main`](../src/main.cc) parses the command line and routes special modes.
   On the player path it establishes runtime paths and locks, loads configuration,
   applies graphics launch policy, and assembles runtime dependencies.
2. [`mocktail::legacy::Run`](../src/legacy/legacy_runtime.cc) registers JNI
   classes, initializes the window, loads the guest library through the linker,
   and resolves `JNI_OnLoad` and guest interfaces.
3. The runtime loop polls live configuration, pumps window events, processes
   input and launch requests, and applies pacing. On the normal windowed exit
   path, it shuts down audio and guest-facing lifecycles before the window;
   the caller then stops remaining background services and bridges. Error and
   headless paths have different control flow.

Other executables have their own entry points, including the
[settings application](../src/ui/mocktail_settings.cc),
[updater](../src/update/main.cc), [webview helper](../src/webview/mocktail_webview_helper.cc),
[plugin helper](../src/plugins/helper/main.cc), and [VR probe](../src/vr/probe_main.cc).

## Follow a change

- **Configuration:** [`ParseCommandLine`](../src/runtime/command_line.cc)
  handles CLI options. [`LoadRuntimeConfig`](../src/runtime/runtime_config_file.cc)
  reads runtime configuration, while
  [`runtime_config_file.cc`](../src/runtime/runtime_config_file.cc) handles
  file-backed settings. The legacy loop calls `ApplyLiveConfig` for supported
  live changes.
- **Input:** [`PumpEvents`](../src/window/window.cc) reads SDL events and uses
  [`ConvertSdlEvent`](../src/platform/sdl_event_converter.cc) to translate
  them. The legacy loop also processes platform and XR input.
- **External launches:** `ExternalLaunchBroker::ForwardToOwner`, `Drain`, and
  the queue implementation in
  [`external_launch_broker.cc`](../src/runtime/external_launch_broker.cc)
  connect a second invocation to the running owner. The legacy loop drains
  launch requests through the experience composition.
- **Graphics:** [`graphics_launch_policy.cc`](../src/runtime/graphics_launch_policy.cc)
  applies launch policy, and [`window.cc`](../src/window/window.cc) chooses
  window and backend setup paths. The
  [Vulkan loader adapter](../src/graphics/bionic_vulkan_loader_adapter.cc)
  provides swapchain and present entry points. Backend fallback is conditional;
  do not assume every graphics failure retries another backend.
- **Ownership and concurrency:** The window event pump runs in the legacy loop,
  while window code distinguishes the main and render threads. The external
  launch broker owns a worker and synchronized queues; the audio sink also
  coordinates device switching and shutdown. Trace the relevant lifecycle in
  [`external_launch_broker.cc`](../src/runtime/external_launch_broker.cc),
  [`sdl_audio_sink.cc`](../src/audio/sdl_audio_sink.cc), and the runtime before
  changing resource ownership or shutdown order.

## Working on the architecture

Trace affected backend and VR variants, JNI interfaces, and ownership boundaries
before changing a path. See the [contribution guide](../CONTRIBUTING.md) and
[CI testing guide](ci-testing.md) for review and test requirements. For
performance changes, use the [benchmarking guide](BENCHMARKING.md) and
[in-game measurement guide](AYAZ_OLCUM.md); a static code path alone does not
establish gameplay performance.
