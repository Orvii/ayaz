# Optional ETC2/EAC Wave32 decoding

In the Ayaz launcher, open **Grafik ve CPU / Graphics and CPU** and enable
**ETC2 GPU Wave32 (deneysel) / ETC2 GPU Wave32 (experimental)**.
The default is off. The selection is saved in local launcher settings and
exported in profiles as a boolean `texture_wave32`; old profiles default
to off. The compatibility/upstream Nightcap profile ignores this option.

CLI (dry run does not launch the game):

    nightcap-perf wave32-max --dry-run
    nightcap-perf wave32-perf
    nightcap-perf 'wave32-max-record@auto:native'

For native developers, set `AYAZ_ETC2_WAVE_SIZE=32`; unset or `auto` uses
the driver default. Applies to the next Player launch.

## Scope and hardware support

Only Ayaz's own integer ETC2/EAC decode compute pipeline receives the
required subgroup size of 32. No Roblox shader, APK, guest binary, Mesa
code, global driver configuration, texture format, precision, synchronization
or workgroup dimensions are changed. BC encoding and upscale pipelines
remain on driver defaults. The initial experiments showed a regression in
the combined decode/scale workload, so this PR deliberately does not force
Wave32 for those other pipelines.

The Vulkan adapter checks the effective instance/device API versions, the
subgroup-size-control feature, required compute-stage support, minimum and
maximum subgroup size and capacity for the two subgroups in an 8x8
workgroup. Vulkan 1.3 core support or the advertised
`VK_EXT_subgroup_size_control` extension on Vulkan 1.1/1.2 is required.
Already-enabled subgroup features are reused; explicitly disabled features
are respected. No guest feature chain or extension array is mutated by
the new policy.

AMD RDNA supports 32- and 64-lane waves; older GCN (e.g. RX 560) generally
uses Wave64. NVIDIA normally runs 32-lane warps, so the option may simply
match its existing behavior. Intel support varies. Actual support is
queried from Vulkan, not inferred from a model name.

If the optional device feature request fails with an unsupported-feature,
unsupported-extension or initialization error, device creation is retried
without the addition. The decode pipeline also retries without the optional
subgroup requirement on those errors (or VK_ERROR_UNKNOWN). OOM and device
loss are not retried by the pipeline creation helper. If the existing GPU
decoder self-test rejects a successfully created Wave32 pipeline, the normal
GPU path is tested before the existing CPU fallback. Kept-device and
parked-decoder reuse keys include the policy. The log reports Wave32 or
driver default when GPU decoding is enabled.

References:
- https://gpuopen.com/learn/rdna-performance-guide/
- https://docs.vulkan.org/guide/latest/subgroups.html

## Local measurements

Ryzen 5 5600 / Radeon RX 6600 (RADV NAVI23, Mesa 26.3.3).
GPU timestamps around a 1024x1024 decode dispatch, 31 measured samples
after 12 warmups, five alternating pairs, median of medians.
No game was launched. This is not a gameplay FPS benchmark.

| Format | Main default (us) | Main Wave32 (us) | Time reduction |
| --- | ---: | ---: | ---: |
| ETC2 RGB8 | 520.48 | 503.52 | 3.26% |
| ETC2 RGBA8 | 580.00 | 551.36 | 4.94% |
| EAC R11 | 211.32 | 208.52 | 1.33% |
| EAC RG11 | 1132.16 | 558.40 | 50.68% |
| EAC RG11 signed | 1138.40 | 552.56 | 51.46% |

Earlier experiments on PR #19's independently optimized shader produced
smaller incremental improvements (RG11 15.73%, signed RG11 16.14%).
Do not add those percentages to the main-based measurements. The final
combined branch needs its own benchmark. Other GPUs may have different
performance, and real gameplay gains depend on the texture workload.

The focused GPU regression compares seven ETC2/EAC formats against the CPU
decoder, including odd extents, padded rows and multiple layers. Unsupported
hardware skips the opt-in GPU test, while policy and error fallback unit
tests always run.

    cmake --build build --target etc2_gpu_decoder_test vulkan_object_reuse_test
    ctest --test-dir build -R '^(Etc2GpuDecoderTest|TextureWave32Test|VulkanObjectReuseTest)' --output-on-failure
    AYAZ_ETC2_WAVE_SIZE=auto build/tests/etc2_gpu_decoder_test --gtest_also_run_disabled_tests --gtest_filter=Etc2GpuDecoderTest.DISABLED_BenchmarkWave32DecodeFormats
    AYAZ_ETC2_WAVE_SIZE=32 build/tests/etc2_gpu_decoder_test --gtest_also_run_disabled_tests --gtest_filter=Etc2GpuDecoderTest.DISABLED_BenchmarkWave32DecodeFormats
