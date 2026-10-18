#pragma once

// The venue's host profile: what a deployed venue wants from the machine it
// runs on, and whether this machine is set that way.
//
// The profile is a small "key = value" file (stack/deploy/host/venue.profile).
// Setting a machine that way needs root, so it is a keyed request to the
// operator (stack/deploy/host/README.md); checking it needs none: every fact
// here is read from /proc and /sys as a normal user. The checks take the
// files' contents rather than the files, so the tests feed them another
// machine's contents on any machine.

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hft {

struct HostProfile {
  // one pinned hot thread on each
  std::vector<int> hot_cpus;
  // isolcpus=domain,managed_irq, nohz_full and rcu_nocbs on hot_cpus
  bool isolate_hot_cpus = false;
  // where movable interrupts go; never a hot CPU
  std::optional<std::vector<int>> irq_affinity;
  // kernel.watchdog_cpumask leaves hot_cpus out
  bool watchdogs_off_hot_cpus = false;
  // each hot CPU's cpufreq governor
  std::optional<std::string> governor;
  // and its EPP: a name, or 0-255
  std::optional<std::string> energy_performance_preference;
  // the ACPI platform profile
  std::optional<std::string> platform_profile;
  // intel_pstate's no_turbo, 0 or 1
  std::optional<int> no_turbo;
  // always, madvise or never
  std::optional<std::string> transparent_hugepage;
  // 2 MiB pages reserved, at least
  std::optional<long> huge_pages;
};

// "key = value" lines; '#' starts a comment. A key left out is not checked,
// except hot_cpus, which every profile needs. A yes/no key set to no is not
// checked either. Throws std::invalid_argument naming the line for an
// unknown or repeated key or a bad value.
[[nodiscard]] HostProfile parse_host_profile(std::string_view text);

// The interrupts' handler names as /proc/interrupts prints them ("nvme0q1",
// "PCIe PME, pciehp"), by number; none for an interrupt without a handler.
[[nodiscard]] std::map<int, std::string>
parse_interrupt_names(std::string_view proc_interrupts);

// Whether the kernel, not the administrator, places this interrupt, so that
// writing it a new affinity fails (EIO). The kernel tells only root which
// these are (debugfs), so they are known by name: NVMe's I/O queues, which
// the driver has the kernel spread over the CPUs. Each fires only for I/O
// submitted on its own CPU.
[[nodiscard]] bool is_kernel_managed_irq(std::string_view name);

// What the checks read, as the files hold it: nullopt for a file this
// machine does not have (a VM without cpufreq, a CPU without intel_pstate).
struct HostFacts {
  struct Irq {
    int irq = 0;
    // /proc/irq/N/effective_affinity_list: where it is delivered now
    std::string effective;
    // /proc/irq/N/smp_affinity_list: where it may be delivered
    std::string allowed;
  };
  struct Cpu {
    int cpu = 0;
    // cpuN/cpufreq/scaling_governor
    std::optional<std::string> governor;
    // cpuN/cpufreq/energy_performance_preference
    std::optional<std::string> energy_preference;
    // cpuN/cpufreq/scaling_cur_freq
    std::optional<std::string> cur_khz;
  };
  // /sys/devices/system/cpu/online
  std::optional<std::string> online;
  // /proc/cmdline
  std::optional<std::string> cmdline;
  // /sys/devices/system/cpu/isolated
  std::optional<std::string> isolated;
  // /sys/devices/system/cpu/nohz_full
  std::optional<std::string> nohz_full;
  // /proc/irq/default_smp_affinity, a hex mask
  std::optional<std::string> default_irq_affinity;
  // /proc/sys/kernel/watchdog_cpumask
  std::optional<std::string> watchdog_cpumask;
  // /proc/interrupts
  std::optional<std::string> interrupts;
  // /proc/irq/N, by number
  std::vector<Irq> irqs;
  // the profile's hot CPUs, in its order
  std::vector<Cpu> hot;
  // /sys/devices/system/cpu/intel_pstate/no_turbo
  std::optional<std::string> no_turbo;
  // /sys/firmware/acpi/platform_profile
  std::optional<std::string> platform_profile;
  // /sys/kernel/mm/transparent_hugepage/enabled
  std::optional<std::string> transparent_hugepage;
  // /proc/meminfo
  std::optional<std::string> meminfo;
};

// This machine's (Linux; elsewhere every file is missing).
[[nodiscard]] HostFacts read_host_facts(const std::vector<int> &hot_cpus);

// One line of host_check's report.
struct ProfileRow {
  std::string name; // at most 24 characters
  std::string value;
  bool ok = false;
  // when not ok: the step of the operator's request that changes it
  std::string fix;
  // lines under the value, such as the interrupts on each hot CPU
  std::vector<std::string> details;
};

// One row per item the profile asks for, in the order the request applies
// them: kernel command line, interrupts, frequency, memory. Contents that
// cannot be parsed make their row fail; nothing throws.
[[nodiscard]] std::vector<ProfileRow>
check_host_profile(const HostProfile &profile, const HostFacts &facts);

} // namespace hft
