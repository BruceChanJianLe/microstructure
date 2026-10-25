#pragma once

// Cache-line sizes, for laying out data that different threads write.
//
// Cores keep memory coherent one cache line at a time.
// Two variables on the same line, written by two different cores, make
// that line bounce between them on every write even though the threads
// share nothing - false sharing.

#include <cstddef>

namespace hft::core {

// One cache line: the unit a core reads, writes and keeps coherent.
// 64 bytes on x86-64 and most ARM cores, 128 on Apple silicon.
#if defined(__APPLE__) && defined(__aarch64__)
inline constexpr std::size_t kCacheLine = 128;
#else
inline constexpr std::size_t kCacheLine = 64;
#endif

// How far apart data written by different threads must start so that it
// never shares a line, including neighbouring lines the CPU fetches on its
// own. On x86-64, Intel's L2 prefetcher pulls 64-byte lines in aligned
// pairs (since Sandy Bridge), hence 128. On 64-bit ARM, GCC and Clang both
// use 256. std::hardware_destructive_interference_size is the standard's
// name for this, but its value may change with compiler flags (GCC warns
// about it with -Winterference-size), which makes it unsafe in a header.
#if defined(__aarch64__)
inline constexpr std::size_t kNoFalseSharing = 256;
#else
inline constexpr std::size_t kNoFalseSharing = 128;
#endif

} // namespace hft::core
