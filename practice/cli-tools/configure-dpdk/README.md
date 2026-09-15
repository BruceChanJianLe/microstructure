> Installing and Configuring DPDK

Thought process!
```
Physical NIC -> PCI Device -> VFIO-PCI -> DPDK EAL -> Poll Mode Driver -> testpmd -> High-Speed Packet Processing
```

## Building & Installing DPDK

```bash
git clone https://github.com/dpdk/dpdk.git
cd dpdk
git tag --sort=-version:refname | head
# v26.07 is the latest one as of the time of writing
```

Note that you should not use the rc tags as they as for release candidate.  

```bash
sudo apt install -y build-essential meson ninja-build python3-pyelftools libnuma-dev
meson setup -Dexamples=all build

# Audit the build configuration
meson configure build
```

Install dpdk:  
```bash
sudo meson install -C build
sudo ldconfig
```

Seems like meson install will do the ldconfig setup to linking the libraries,
but oh well, let's be safe.  

## Analysis the Available Hardware

Noted that note all NIC works with DPDK, generally, Wi-Fi card is not supported
so you want to check before doing it.  

```bash
sudo ./usertools/dpdk-devbind.py --status
```

Output:  
```bash
Network devices using kernel driver
===================================
0000:81:00.0 'Ethernet Controller I226-V 125c' if=enp129s0 drv=igc unused= *Active*
0000:82:00.0 'Wi-Fi 7(802.11be) AX1775*/AX1790*/BE20*/BE401/BE1750* 2x2 272b' if=wlp130s0f0 drv=iwlwifi unused= *Active*

Baseband devices using kernel driver
====================================
0000:00:0b.0 'Arrow Lake NPU ad1d' drv=intel_vpu unused=

No 'Crypto' devices detected
============================

No 'DMA' devices detected
=========================

No 'Eventdev' devices detected
==============================

No 'Mempool' devices detected
=============================

No 'Compress' devices detected
==============================

No 'Misc (rawdev)' devices detected
===================================

No 'Regex' devices detected
===========================

No 'ML' devices detected
========================
```

Pay attention to `drv` to know whether it supports dpdk, of course, you can
always google or ask AI! I have a small table for reference below:  

| Kernel Driver (drv=) | Associated DPDK PMD | Supported Hardware Series |
|---|---|---|
| igc | librte_net_igc or e1000 | Intel I225 / I226 Series |
| ixgbe | librte_net_ixgbe | Intel 10G (X520, X540, X550) |
| i40e | librte_net_i40e | Intel 10G/40G (X710, XL710) |
| ice | librte_net_ice | Intel 100G (E810 series) |
| mlx5_core | librte_net_mlx5 | NVIDIA / Mellanox ConnectX-4/5/6/7 |
| bnxt | librte_net_bnxt | Broadcom NetXtreme controllers |

## Configure Hugepages

Somehow you will need hugepages for it work, so let's configure that. I mean...
DPDK uses hugepages to obtain large, efficiently managed memory regions for
packet buffers. Hugepages are a fundamental part of DPDK's memory architecture.

Check current settings with:  
```bash
grep -i Huge /proc/meminfo
```

Reserve 1GB using 2MB pages:  
```bash
sudo sysctl -w vm.nr_hugepages=512
```

Output:  
```bash
AnonHugePages:         0 kB
ShmemHugePages:   768000 kB
FileHugePages:    397312 kB
HugePages_Total:     512
HugePages_Free:      512
HugePages_Rsvd:        0
HugePages_Surp:        0
Hugepagesize:       2048 kB
Hugetlb:         1048576 kB
```

Create the mount point for hugepages:  
```bash
sudo mkdir -p /dev/hugepages
sudo mount -t hugetlbfs nodev /dev/hugepages
```

## Loading Kernel Modules for DPDK

Always do a dry-run people:  
```bash
modprobe --show-depends vfio-pci
```

Do it!  
```bash
sudo modprobe vfio_pci
```

Verify:  
```bash
lsmod | grep vfio
```

VFIO provides a controlled mechanism for userspace applications to access
hardware while retaining kernel-level isolation through IOMMU facilities.
DPDK documentation recommends VFIO for modern systems rather than relying on
legacy UIO drivers.  

| Term | Full Name | What It Is |
|---|---|---|
| VFIO | Virtual Function I/O | Kernel framework for safe userspace device access, enforced via IOMMU |
| IOMMU | Input–Output Memory Management Unit | Hardware that restricts device DMA to only permitted memory regions |
| UIO | Userspace I/O | Older framework for userspace device access, with no IOMMU protection |

## Using DPDK

Choose a secondary NIC that is not carrying your current network connection.
However, sometimes you might have to push the connection to Wi-Fi while we want
dpdk to work on Ethernet NIC.  

To swap the default NIC to Wi-Fi NIC you can refer to [this](https://github.com/brucechanjianle/linux-network).  

```bash
sudo ./usertools/dpdk-devbind.py --status-dev net
```

Output:  
```bash
Network devices using kernel driver
===================================
0000:81:00.0 'Ethernet Controller I226-V 125c' if=enp129s0 drv=igc unused=vfio-pci *Active*
0000:82:00.0 'Wi-Fi 7(802.11be) AX1775*/AX1790*/BE20*/BE401/BE1750* 2x2 272b' if=wlp130s0f0 drv=iwlwifi unused=vfio-pci *Active*
```

We record the PCI address:  
```bash
0000:81:00.0
```

Inspect the specific PCI device (here it is 0000:81:00.0):  
```bash
lspci -nnk -s 0000:81:00.0
```

Output:  
```bash
81:00.0 Ethernet controller [0200]: Intel Corporation Ethernet Controller I226-V [8086:125c] (rev 04)
	Subsystem: Lenovo Device [17aa:3801]
	Kernel driver in use: igc
	Kernel modules: igc
```

Now first turn off the NIC and ensure it is not in use before binding it!  
```bash
sudo ip link set enp129s0 down
```

Moment of truth, bind NIC to VFIO! (replace the PCI with yours!)
```bash
sudo ./usertools/dpdk-devbind.py --bind=vfio-pci 0000:81:00.0
```

Check status again!  
```bash
sudo ./usertools/dpdk-devbind.py --status
```

The NIC should now appear under something similar to:
```bash
Network devices using DPDK-compatible driver
============================================
0000:81:00.0 'Ethernet Controller I226-V 125c' drv=vfio-pci unused=igc

Network devices using kernel driver
===================================
0000:82:00.0 'Wi-Fi 7(802.11be) AX1775*/AX1790*/BE20*/BE401/BE1750* 2x2 272b' if=wlp130s0f0 drv=iwlwifi unused=vfio-pci *Active*

Baseband devices using kernel driver
====================================
0000:00:0b.0 'Arrow Lake NPU ad1d' drv=intel_vpu unused=vfio-pci

No 'Crypto' devices detected
============================

No 'DMA' devices detected
=========================

No 'Eventdev' devices detected
==============================

No 'Mempool' devices detected
=============================

No 'Compress' devices detected
==============================

No 'Misc (rawdev)' devices detected
===================================

No 'Regex' devices detected
===========================

No 'ML' devices detected
========================
```

**NOTE**:  
> Linux's normal Ethernet driver no longer owns that NIC. DPDK can now access
> the device through its Poll Mode Driver.
> The interface may disappear from commands such as ip link. That is expected
> while DPDK owns the device.


Test:  
```bash
sudo dpdk-testpmd -l 0-3 -n 2 -- -i
```

- dpdk-testpmd launches DPDK's packet-processing test application.
- `-l 0-3` assigns four logical CPU cores.
- `-n 2` specifies memory channels.
- `-a` explicitly adds the PCI device.
- `--` separates EAL arguments from testpmd arguments.
- `-i` starts the interactive console.

And when you see `testpmd>`, start typing
```bash
start
show port info all
show port stats all
stop
quit
```

Another way to test is to run the build examples:  
```bash
cd build/examples
sudo ./dpdk-helloworld -l 0-1 -n 2
```

## IOMMU

To know your iommu:  
```bash
readlink /sys/bus/pci/devices/0000:81:00.0/iommu
```

Output:  
```bash
../../../../kernel/iommu_groups/21
```

Inspect the group:  
```bash
ls -l /sys/kernel/iommu_groups/21/devices
```

Output:  
```bash
total 0
lrwxrwxrwx 1 root root 0 Sep 15 21:54 0000:81:00.0 -> ../../../../devices/pci0000:80/0000:80:1c.0/0000:81:00.0
```

This shows the PCI devices sharing the same IOMMU isolation boundary. If your
physical NIC shares an IOMMU group with another device, do not randomly unbind
the other device.  

VFIO has restrictions based on IOMMU grouping, and physical devices may require
appropriate group ownership.  

## Reference:

- https://www.youtube.com/watch?v=0yDdMWQPCOI
