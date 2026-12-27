#include "window/nightcap_ioctl_detail.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

namespace mocktail::window::detail {
namespace {

TEST(NightcapIoctlDetailTest, KeepsFullRequestWithoutReadingArgumentPointer) {
  const std::vector<std::uint64_t> values{
      128, 0xfedcba9876543210ULL, 0xdeadbeefULL, 0, 0, 0, 0x7000, 0x8000};
  EXPECT_EQ(NightcapIoctlRequest(values), " request=0xfedcba9876543210");
}

TEST(NightcapIoctlDetailTest, DoesNotMistakeShortBlockedRecordForArguments) {
  EXPECT_TRUE(NightcapIoctlRequest({}).empty());
  EXPECT_TRUE(NightcapIoctlRequest({0x7000, 0x8000}).empty());
  EXPECT_TRUE(NightcapIoctlRequest({128, 0x1234, 0, 0, 0, 0, 0x7000}).empty());
}

TEST(NightcapIoctlDetailTest, DistinguishesZeroRequestFromMissingRequest) {
  EXPECT_EQ(NightcapIoctlRequest({128, 0, 0, 0, 0, 0, 0x7000, 0x8000}),
            " request=0x0");
}

}  // namespace
}  // namespace mocktail::window::detail
