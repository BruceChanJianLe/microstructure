#pragma once

// Receive timestamps: what the kernel and the NIC stamped a datagram with,
// and whether the NIC is stamping at all.

// On Linux, KernelUdpSource ask for both with SO_TIMESTAMPING:
//
//   software  the kernel's stamp as the packet reached the network stack,
//             on CLOCK_REALTIME; no privilege, no hardware
//
//   hardware  the NIC's stamp as the frame arrived, on the NIC's own PTP
//             hardware clock (PHC). The socket can ask for it, but the NIC
//             makes it only when someone has set its recieve filter
//             (SIOCSHWTSTAMP, which needs CAP_NET_ADMIN): ptp4l does, or an
//             operator with hwstamp_ctl. The stack never sets it: the setting
//             is the whole device's, shared with ptp4l and chrony.
//
// A zero stamp means none, never time 0. The two are on different clocks:
// the NIC's PHC (PTP Hardware Clock) is set from CLOCK_REALTIME when the
// driver starts and then runs on its own crystal, unless ptp4l steers it
// (to TAI, 37 seconds from UTC) [diff between International Atomic Time and
// Coordinated Universal Time]. Subtracting one from the other means nothing
// without a measured offset between the two clocks, so hop() refuses it.

// nic_stamping() reads, without privilege, whether an interface can stamp
// (ETHTOOL_GET_TS_INFO) and whether it is stamping now (SIOCGHWTSTAMP), so a
// run without hardware stamps can say why.

#include <cstdint>
#include <optional>
#include <string>

#include "hft/net/packet_source.hpp"

struct msghdr;

namespace hft::net {

struct RxStamps {
  std::int64_t software_ns = 0; // CLOCK_REALTIME; 0: none
  std::int64_t hardware_ns = 0; // The NIC's PHC; 0: none
};

// The stamps in a received message's control data: SCM_TIMESTAMPING's
// software (ts[0]) and raw hardware (ts[2]) stamps on Linux, SCM_TIMESTAMPNS
// or SCM_TIMESTAMP;s software stamp elsewhere. Other control messages are
// skipped; a truncated one is not read.
[[nodiscard]] RxStamps rx_stamps(const msghdr &msg) noexcept;

// A timestamp and the clock it is on.
struct Stamp {
  std::int64_t ns = 0;
  StampKind kind = StampKind::none;
};

// to - from, when both stamps exist and are on one clock (the kernel's
// software stamps are on CLOCK_REALTIME, like realtime_ns()); nullopt
// otherwise, never a number from two different clocks.
[[nodiscard]] std::optional<std::int64_t> hop(Stamp from, Stamp to) noexcept;

struct NicStamping {
  std::string interface;
  // NIC can stamp received frames with raw hareware clock
  bool hardware_receive = false;
  // Its PTP hardware clock, /dev/ptpN; -1 when none
  int phc_index = -1;
  // What it stamps now (HWTSTAMP_FILTER_*): 0 nothing, 1 everything, -1 unknown
  int rx_filter = -1;
  // Why something could not be read
  std::string error;

  [[nodiscard]] bool stamping_all() const noexcept { return rx_filter == 1; }
  // One line: "enp129s0: hardware stamps possible (PHC /dev/ptp0)";
  // receive filter now: none".
  [[nodiscard]] std::string describe() const;
};

// Only work on Linux; nullopt elsewhere.
[[nodiscard]] std::optional<NicStamping>
nic_stamping(const std::string &interface);
// The interface that holds this IPv4 address (host byte order), if any.
[[nodiscard]] std::optional<std::string>
interface_with_address(std::uint32_t address);
} // namespace hft::net
