#include "hft/common/hugepages.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <stdexcept>

namespace {

constexpr std::size_t kMiB = std::size_t{1024} * 1024;

bool pool_has(std::size_t pages) {
  const auto pool = hft::huge_page_pool();
  return pool.free >= static_cast<long>(pages);
}

TEST(HugePageBuffer, RoundsUpToWholeHugePagesAndAligns) {
  const auto buffer = hft::HugePageBuffer::allocate(3 * kMiB);
  EXPECT_EQ(buffer.size(), 4 * kMiB);
  const auto addr = reinterpret_cast<std::uintptr_t>(buffer.bytes().data());
  EXPECT_EQ(addr % hft::HugePageBuffer::kHugePageSize, 0u);
}

TEST(HugePageBuffer, IsZeroedAndWritable) {
  auto buffer = hft::HugePageBuffer::allocate(1);
  auto bytes = buffer.bytes();
  ASSERT_EQ(bytes.size(), 2 * kMiB);
  EXPECT_EQ(bytes.front(), std::byte{0});
  EXPECT_EQ(bytes.back(), std::byte{0});
  bytes.front() = std::byte{42};
  bytes.back() = std::byte{7};
  EXPECT_EQ(buffer.bytes().front(), std::byte{42});
  EXPECT_EQ(buffer.bytes().back(), std::byte{7});
}

TEST(HugePageBuffer, UsesTheReservedPoolWhenThereIsOne) {
  const auto buffer = hft::HugePageBuffer::allocate(2 * kMiB);
  if (pool_has(1)) {
    EXPECT_EQ(buffer.backing(), hft::PageBacking::hugetlb) << buffer.note();
  } else {
    EXPECT_NE(buffer.backing(), hft::PageBacking::hugetlb);
    EXPECT_FALSE(buffer.note().empty()) << "a fallback must say why";
  }
}

TEST(HugePageBuffer, CanInsistOnTheReservedPool) {
  if (pool_has(1)) {
    const auto buffer =
        hft::HugePageBuffer::allocate(2 * kMiB, /*require_hugetlb=*/true);
    EXPECT_EQ(buffer.backing(), hft::PageBacking::hugetlb);
  } else {
    EXPECT_THROW(
        (void)hft::HugePageBuffer::allocate(2 * kMiB, /*require_hugetlb=*/true),
        std::runtime_error);
  }
}

TEST(HugePageBuffer, MovesOwnership) {
  auto a = hft::HugePageBuffer::allocate(1);
  const auto *data = a.bytes().data();
  auto b = std::move(a);
  EXPECT_EQ(b.bytes().data(), data);
  // NOLINTBEGIN(bugprone-use-after-move,clang-analyzer-cplusplus.Move):
  // checking the moved-from state
  EXPECT_EQ(a.size(), 0u);
  // NOLINTEND(bugprone-use-after-move,clang-analyzer-cplusplus.Move)
  a = std::move(b);
  EXPECT_EQ(a.bytes().data(), data);
}

TEST(HugePageBuffer, RejectsZeroBytes) {
  EXPECT_THROW((void)hft::HugePageBuffer::allocate(0), std::invalid_argument);
}

} // namespace
