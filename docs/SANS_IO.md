# Pragmatic sans-IO architecture

Nightcap is moving protocol, policy, and state-machine code out of operating
system calls and into deterministic cores. The goal is testability and clearer
ownership, not architectural purity: a thin imperative shell is still allowed
where the platform, GPU, or performance characteristics make it the better
tool.

## Model

Each migrated subsystem has two layers:

- **Core** — plain data, deterministic transitions, no blocking calls, no
  filesystem/network/threads/mutexes/logging, no implicit clock or randomness.
  Time, random values, and results of external operations arrive as inputs.
  Desired external work is returned as commands or recorded for the shell.
- **Shell** — owns the runtime integration: files, sockets, HTTP, threads,
  locks, logging, timers, Vulkan/EGL/SDL/GLib handles, JNI entry points, and
  process lifecycle. It executes core commands and feeds outcomes back as
  events.

Core code may use standard containers and pure parsing helpers. Using a platform
header for a pure conversion (for example `inet_pton` in IPv4 parsing) is
acceptable when replacing it would only add risk.

## Imperative boundary that stays a sans-IO target

SDL, JNI, ABI shims, Vulkan, EGL, OpenXR, and audio entry points are not
out of scope. The actual API/syscall call is the thin port boundary; the state
transition, policy, and lifetime decisions around it still move to a core with
injected port inputs. Concretely:

- ABI shims and symbol interceptors (`src/compat`, `src/libc_shim`,
  `src/linker`, `src/jnivm`) keep the syscall/JNI wrapper thin and move their
  bookkeeping and policy into cores tested with fake results.
- Vulkan/EGL/OpenXR/SDL/audio adapters keep handles and API objects in the
  shell, but swapchain lifetime, object reuse, fallback selection, validation,
  and scheduling are deterministic cores. `SwapchainRetirementCore`,
  `SharedWindowSurfaceCore`, and `KeptVulkanObject` follow this split.
- Hot render/audio paths may batch or copy data into the shell only when a
  measured cost requires it; the decision layer still uses plain inputs.

Avoid generic event buses or virtual dispatch without a concrete consumer and
a test that gets simpler. When in doubt, make the driver call itself the port
and keep every decision on this side of it.

## Conventions

- Pass `now` (monotonic or wall-clock domain named in the type/parameter) into
  core methods; never call `steady_clock::now()` inside a core.
- Return typed outcomes (`Updated`, `Rejected`, `NeedsFetch`, etc.) or commands
  instead of performing side effects. Keep commands data-only.
- Parse external bytes into validated values in the core; the shell only reads
  and writes bytes/files/connections.
- Keep existing public facades as shells so call sites migrate incrementally.
- Every core transition should have a deterministic unit test that runs without
  sleeps, temp files, network access, or a GPU.

## Migration order

1. **Foundation and examples** — document conventions; migrate leaf state
   machines first. `ServerLocationCore` is the reference slice: cache parsing,
   refresh freshness/retry policy, lookups, and serialization are pure; the
   existing `ServerLocationList` handles files, fetch callback, mutex, and logs.
2. **Runtime policy** — config validation/editing, launch and compatibility
   decisions, update preflight and provider parsing, store-purchase guards,
   running-instance/session state. Keep process/filesystem operations in their
   current shells.
3. **Protocols and bridges** — STUN/server-status parsing, auth/update HTTP
   providers, plugin wire protocol/fetch policy, webview and JNI bridge state
   machines. Parse and decide in cores; sockets, curl, and JNI calls stay in
   shells.
4. **UI and VR** — overlay layout/input/animation models, launcher model,
   virtual keyboard/XR controller state (already largely pure), and text
   editing. Extract remaining timing/gesture transitions and keep rendering /
   SDL event sources imperative.
5. **Graphics and audio policy** — present-mode selection, texture-memory and
   upload scheduling policy, ETC2 work planning, swapchain retirement,
   audio-buffer policy. Do not wrap the Vulkan/SDL drivers themselves in a
   generic sans-IO layer.

## Current reference slices

- `nightcap::servers::ServerLocationCore`
  (`include/runtime/server_location_core.h`) contains cache parsing, refresh and
  retry policy, lookup, and serialization. `ServerLocationList` remains the
  compatibility facade and imperative shell.
- `mocktail::graphics::SwapchainRetirementCore` and
  `SharedWindowSurfaceCore`
  (`include/mocktail/graphics/swapchain_retirement_core.h`) contain Vulkan
  swapchain/surface lifetime state without locks, driver calls, or threads.
  `SwapchainRetirement` and `SharedWindowSurface` are the thread-safe shells
  used by the Vulkan adapter. `KeptVulkanObject` is already a pure reuse
  policy.
- `jnivm::JniMethodRegistryCore`, `jnivm::JniLocalFrameCore`, and the JNI
  string/cookie codecs in `include/jnivm/jni_core.h` contain method-id
  interning, local-reference frame accounting, modified-UTF-8/UTF-16
  conversion, and cookie header parsing without JNI, locks, or IO. JNI native
  entry points stay in `jnivm.cc`/`jni_references.cc`/`jni_strings.cc`; file and
  environment reads moved behind `src/jnivm/jni_host.cc`.
- `mocktail::graphics::FilterPresentModesInto`
  (`include/mocktail/graphics/present_mode_policy.h`) is the allocation-free
  present-mode decision core. The Vulkan adapter uses stack/inline scratch for
  present-mode queries, submit rewrites, pool release lists, and image
  barriers instead of per-call heap vectors.
- Steady-state audio and ABI hot paths avoid per-call heap storage: SDL
  playback reuses held-buffer vectors and a fixed release-context pool; the
  socket compat path parses control messages and slices iovecs inline.
  Allocation-counting coverage lives in `tests/jnivm_core_test.cc` and
  `tests/jnivm_fmod_write_allocation_test.cc`.
