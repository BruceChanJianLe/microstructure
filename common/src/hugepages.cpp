#include "hft/common/hugepages.hpp"

#include <sys/mman.h>
#include <unistd.h>

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <new>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>

namespace hft {

namespace {

constexpr std::size_t kHuge = HugePageBuffer::kHugePageSize;

std::size_t round_up(std::size_t bytes, std::size_t to) {
  return (bytes + to - 1) / to * to;
}

std::byte *map_aligned(std::size_t size) {
  const std::size_t padded = size + kHuge;
  void *raw = mmap(nullptr, padded, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANON, -1, 0);
  if (raw == MAP_FAILED) {
    throw std::bad_alloc();
  }

  auto *base = static_cast<std::byte *>(raw);
  const auto addr = reinterpret_cast<std::uintptr_t>(base);
  auto *aligned = base + (round_up(addr, kHuge) - addr);
  const std::size_t head = static_cast<std::size_t>(aligned - base);
  const std::size_t tail = padded - head - size;

  if (head != 0)
    munmap(base, head);
  if (tail != 0)
    munmap(aligned + size, tail);
  return aligned;
}

} // namespace

const char *to_string(PageBacking backing) noexcept {
  switch (backing) {
  case PageBacking::hugetlb:
    return "hugetlb (explicit 2 MiB pages)";
  case PageBacking::transparent_requested:
    return "normal pages, transparent huge pages requested";
  case PageBacking::normal:
    return "normal pages";
  }
  return "unknown";
}

HugePagePool parse_huge_page_pool(std::string_view text) {
  HugePagePool pool;
  std::istringstream meminfo{std::string(text)};
  std::string key;
  long value = 0;
  while (meminfo >> key >> value) {
    if (key == "HugePages_Total:")
      pool.total = value;
    if (key == "HugePages_Free:")
      pool.free = value;
    // skip the optional "kB" unit
    meminfo.ignore(64, '\n');
  }
  return pool;
}

HugePagePool huge_page_pool() {
  std::ifstream in("/proc/meminfo");
  std::ostringstream text;
  text << in.rdbuf();
  return parse_huge_page_pool(text.str());
}

HugePageBuffer HugePageBuffer::allocate(std::size_t bytes,
                                        bool require_hugetlb) {
  if (bytes == 0) {
    throw std::invalid_argument("HugePageBuffer needs a positive size");
  }

  HugePageBuffer buffer;
  buffer.size_ = round_up(bytes, kHuge);

#if defined(__linux__)
  void *huge = mmap(nullptr, buffer.size_, PROT_READ | PROT_WRITE,
                    MAP_PRIVATE | MAP_ANONYMOUS | MAP_HUGETLB, -1, 0);
  if (huge != MAP_FAILED) {
    buffer.data_ = static_cast<std::byte *>(huge);
    buffer.backing_ = PageBacking::hugetlb;
  } else {
    const int err = errno;
    const auto pool = huge_page_pool();
    buffer.note_ =
        "no explicit huge pages (" + std::string(std::strerror(err)) +
        "; pool has " + std::to_string(pool.free) + " free of " +
        std::to_string(pool.total) + "): reserve them with vm.nr_hugepages";
  }
#else
  buffer.note_ = "explicit huge pages need Linux";
#endif

  if (buffer.data_ == nullptr) {
    if (require_hugetlb) {
      throw std::runtime_error(buffer.note_);
    }
    buffer.data_ = map_aligned(buffer.size_);
#if defined(MADV_HUGEPAGE)
    buffer.backing_ = madvise(buffer.data_, buffer.size_, MADV_HUGEPAGE) == 0
                          ? PageBacking::transparent_requested
                          : PageBacking::normal;
#else
    buffer.backing_ = PageBacking::normal;
#endif
  }

  // Fault every page in now rather than on the hot path.
  std::memset(buffer.data_, 0, buffer.size_);

  buffer.locked_ = mlock(buffer.data_, buffer.size_) == 0;
  if (!buffer.locked_) {
    const std::string why = std::strerror(errno);
    buffer.note_ += (buffer.note_.empty() ? "" : "; ") +
                    std::string("mlock failed (") + why +
                    "): raise the memlock limit";
  }
  return buffer;
}

HugePageBuffer::HugePageBuffer(HugePageBuffer &&other) noexcept
    : data_(std::exchange(other.data_, nullptr)),
      size_(std::exchange(other.size_, 0)), backing_(other.backing_),
      locked_(std::exchange(other.locked_, false)),
      note_(std::move(other.note_)) {}

HugePageBuffer& HugePageBuffer::operator=(HugePageBuffer&& other) noexcept {
  if (this != &other) {
    release();
    data_ = std::exchange(other.data_, nullptr);
    size_ = std::exchange(other.size_, 0);
    backing_ = (other.backing_);
    locked_ = std::exchange(other.locked_, false);
    note_ = std::move(other.note_);
  }
  return *this;
}

HugePageBuffer::~HugePageBuffer() { release(); }

void HugePageBuffer::release() noexcept {
  if (data_ != nullptr) {
    munmap(data_, size_); // also drops any mlock
    data_ = nullptr;
    size_ = 0;
  }
}

} // namespace hft
