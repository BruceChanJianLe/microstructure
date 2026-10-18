#pragma once

// Memory for the hot path: huge pages, faulted in up front, locked in RAM.
//
// A 2 MiB huge page needs one TLB entry where 4 KiB pages need 512, so a
// working set of order books and rings stays TLB-resident. Faulting every
// page in at start-up (and locking it) means the first packet of the day
// does not pay for a page fault.
//
// Explicit huge pages come from a pool an administrator reserves
// (vm.nr_hugepages). Without one, HugePageBuffer falls back to normal pages
// with transparent huge pages requested, and tells you which you got.

#include <cstddef>
#include <span>
#include <string>
#include <string_view>

namespace hft {

enum class PageBacking {
  // explicit 2 MiB pages from the reserved pool
  hugetlb,
  // normal pages, transparent huge pages requested (madvise)
  transparent_requested,
  normal,
};

[[nodiscard]] const char *to_string(PageBacking backing) noexcept;

// The reserved 2MiB pool as /proc/meminfo reports it, -1 for unknown
struct HugePagePool {
  long total = -1;
  long free = -1;
};

[[nodiscard]] HugePagePool huge_page_pool();
[[nodiscard]] HugePagePool parse_huge_page_pool(std::string_view meminfo);

class HugePageBuffer {
public:
  static constexpr std::size_t kHugePageSize = std::size_t{2} * 1024 * 1024;

  // Maps at least `bytes` (rounded up to whole 2 MiB pages), 2MiB aligned,
  // touches every page and tries to mlock() it. Uses the reserved pool when
  // it can; otherwise falls back as described above, unless require_hugetlb
  // is set, in which case it throws std::runtimea_error, Throws
  // std::invalid_argument for bytes == 0
  [[nodiscard]] static HugePageBuffer allocate(std::size_t bytes,
                                               bool require_hugetlb = false);

  HugePageBuffer(HugePageBuffer &&) noexcept;
  HugePageBuffer &operator=(HugePageBuffer &&) noexcept;
  HugePageBuffer(const HugePageBuffer &) = delete;
  HugePageBuffer &operator=(const HugePageBuffer &) = delete;
  ~HugePageBuffer();

  [[nodiscard]] std::span<std::byte> bytes() const noexcept {
    return {data_, size_};
  }
  [[nodiscard]] std::size_t size() const noexcept { return size_; }
  [[nodiscard]] PageBacking backing() const noexcept { return backing_; }
  /**
   * \brief True when mlock() succeeded: the pages cannot be swapped out.
   */
  [[nodiscard]] bool locked() const noexcept { return locked_; }

  /**
   * \brief Why the buffer is not hugetlb-backed or not locked
   *
   * \return empty when it is both
   */
  [[nodiscard]] const std::string &note() const noexcept { return note_; }

private:
  HugePageBuffer() = default;
  void release() noexcept;

  std::byte *data_ = nullptr;
  std::size_t size_ = 0;
  PageBacking backing_ = PageBacking::normal;
  bool locked_ = false;
  std::string note_;
};

} // namespace hft
