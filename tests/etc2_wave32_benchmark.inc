// Timestamp a 1024x1024 decode on the actual compute device, without
// including driver pipeline creation or CPU submit/fence time.
TEST(Etc2GpuDecoderTest, DISABLED_BenchmarkWave32DecodeFormats) {
  const bool wave32 = TextureWave32Requested(std::getenv("AYAZ_ETC2_WAVE_SIZE"));
  auto devices = OpenTestDevices(wave32);
  if (devices.empty()) GTEST_SKIP() << "no Vulkan compute device";
  unsigned tested = 0;
  for (const auto& vk : devices) {
    if (wave32 && !vk.decode_wave32) continue;
    VkPhysicalDeviceProperties props{};
    vk.Instance<PFN_vkGetPhysicalDeviceProperties>(
        "vkGetPhysicalDeviceProperties")(vk.physical_device, &props);
    auto queue_props = vk.Instance<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(
        "vkGetPhysicalDeviceQueueFamilyProperties");
    std::uint32_t count = 0;
    queue_props(vk.physical_device, &count, nullptr);
    std::vector<VkQueueFamilyProperties> families(count);
    queue_props(vk.physical_device, &count, families.data());
    const auto bits = families[vk.family].timestampValidBits;
    if (bits == 0) continue;
    std::string error;
    auto decoder = Etc2GpuDecoder::Create(vk.device, vk.get_device_proc_addr,
                                          &error, false, vk.decode_wave32);
    ASSERT_NE(decoder, nullptr) << error;
    ASSERT_EQ(decoder->DecodeWave32(), vk.decode_wave32);
    ++tested;
    for (auto format : {EtcFormat::kEtc2Rgb8, EtcFormat::kEtc2Rgba8,
                        EtcFormat::kEacR11, EtcFormat::kEacRg11,
                        EtcFormat::kEacRg11Signed}) {
      Etc2GpuJob job;
      job.format = format;
      job.blocks_wide = job.blocks_high = 256;
      job.source_row_blocks = 256;
      job.source_layer_blocks = 256 * 256;
      const VkDeviceSize src_bytes = 256 * 256 * EtcBlockBytes(format);
      HostBuffer src = CreateHostBuffer(vk, src_bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
      HostBuffer dst = CreateHostBuffer(vk, Etc2GpuOutputBytes(job),
                                         VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
      BindAndMap(vk, &src);
      BindAndMap(vk, &dst);
      std::mt19937 rng(417);
      auto* bytes = static_cast<std::uint8_t*>(src.mapped);
      for (VkDeviceSize i = 0; i < src_bytes; ++i) bytes[i] = rng();
      Etc2GpuBinding binding;
      ASSERT_TRUE(decoder->CreateBinding(src.buffer, dst.buffer, &binding));
      VkQueryPoolCreateInfo info{};
      info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
      info.queryType = VK_QUERY_TYPE_TIMESTAMP;
      info.queryCount = 2;
      VkQueryPool pool = VK_NULL_HANDLE;
      ASSERT_EQ(vk.Device<PFN_vkCreateQueryPool>("vkCreateQueryPool")(
          vk.device, &info, nullptr, &pool), VK_SUCCESS);
      auto commands = BeginTestCommands(vk);
      vk.Device<PFN_vkCmdResetQueryPool>("vkCmdResetQueryPool")(commands.buffer, pool, 0, 2);
      auto stamp = vk.Device<PFN_vkCmdWriteTimestamp>("vkCmdWriteTimestamp");
      stamp(commands.buffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, pool, 0);
      ASSERT_TRUE(decoder->Record(commands.buffer, binding, &job, 1));
      stamp(commands.buffer, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pool, 1);
      ASSERT_EQ(vk.Device<PFN_vkEndCommandBuffer>("vkEndCommandBuffer")(commands.buffer),
                VK_SUCCESS);
      const std::uint64_t mask = bits == 64 ? ~std::uint64_t{0} :
                                  (std::uint64_t{1} << bits) - 1;
      std::vector<double> times;
      for (int i = 0; i < 43; ++i) {
        ASSERT_TRUE(SubmitAndWait(vk, {commands.buffer}));
        std::array<std::uint64_t, 2> stamps{};
        ASSERT_EQ(vk.Device<PFN_vkGetQueryPoolResults>("vkGetQueryPoolResults")(
            vk.device, pool, 0, 2, sizeof(stamps), stamps.data(),
            sizeof(std::uint64_t), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT),
            VK_SUCCESS);
        if (i >= 12) times.push_back(((stamps[1] - stamps[0]) & mask) *
                                    double(props.limits.timestampPeriod) / 1000.0);
      }
      std::sort(times.begin(), times.end());
      std::printf("%s: decode format %d: %.2f us\n", vk.name.c_str(),
                  static_cast<int>(format), times[times.size() / 2]);
      DestroyTestCommands(vk, commands);
      vk.Device<PFN_vkDestroyQueryPool>("vkDestroyQueryPool")(vk.device, pool, nullptr);
      decoder->DestroyBinding(binding);
      DestroyHostBuffer(vk, src);
      DestroyHostBuffer(vk, dst);
    }
  }
  CloseTestDevices(&devices);
  if (!tested) GTEST_SKIP() << "no compatible timestamp-capable device";
}
