## Design notes

<details>
<summary><b>Feed handler: the A/B/R rules</b></summary>

<!-- TODO(you): first copy wins, what counts as a gap, when to re-request, when a gap is declared lost and the book marked stale, sessions and heartbeats. -->

</details>

<details>
<summary><b>Sequencer: checked against a reference model</b></summary>

<!-- TODO(you): why an independent Python model, how sequencer_check.py drives both with random streams, what the golden cases cover. -->

</details>

<details>
<summary><b>The SPSC ring</b></summary>

<!-- TODO(you): memory ordering, cache-line separation, the race_demo under TSan, and the latest-price-not-backlog rule when a ring is full. -->

</details>

<details>
<summary><b>The receive path: measured, then pinned</b></summary>

`rx_bench` measures one-way latency from a sender on the same host, split at the kernel's receive timestamp.

Unpinned, normal scheduling:

```bash
./rx_bench --group 239.255.7.7:47001 --count 100000 & ./mcast_send --group 239.255.7.7:47001 --rate 10000 --count 101000
```

```
  sender -> us (one way):    min    1.33  p50    1.49  p90    1.59  p99    1.74  p99.9     1.95  max      7.56 us
  sender -> kernel RX stamp: min    0.47  p50    0.51  p90    0.56  p99    0.65  p99.9     0.76  max      6.49 us
  kernel RX stamp -> us:     min    0.86  p50    1.00  p90    1.09  p99    1.16  p99.9     1.27  max      1.88 us
```

Pinned to a core with `SCHED_FIFO` priority 10:

```bash
./rx_bench --group 239.255.7.7:47001 --count 100000 --cpu 2 --fifo 10 & ./mcast_send --group 239.255.7.7:47001 --rate 10000 --count 101000 --cpu 4
```

```
  sender -> us (one way):    min    1.30  p50    1.46  p90    1.56  p99    1.70  p99.9     1.85  max    561.88 us
  sender -> kernel RX stamp: min    0.47  p50    0.51  p90    0.64  p99    1.28  p99.9     1.40  max      1.65 us
  kernel RX stamp -> us:     min    0.26  p50    0.96  p90    1.05  p99    1.12  p99.9     1.22  max    560.85 us
```

Pinning improves the median but not the tail: one wake-up took 561 µs. The next levers are isolating the core (`isolcpus`, `nohz_full`, moving interrupts off it) and removing the wake-up altogether with busy polling or DPDK.

</details>

<details>
<summary><b>DPDK: building it and the hardware loop</b></summary>

Install DPDK system wide:

```bash
git clone --depth 1 --branch v26.07 https://github.com/DPDK/dpdk.git
cd dpdk
meson setup build -Dbuildtype=release -Dplatform=native
sudo ninja -C build install
sudo ldconfig
```

The hardware loop connects a USB-C Ethernet adapter to the host's own Ethernet port, with the sender in a separate network namespace:

```bash
ip -br link                                   # find the USB-C adapter
sudo ip netns add txns
sudo ip link set <usb> netns txns
sudo ip -n txns addr add 10.88.0.1/24 dev <usb>
sudo ip -n txns link set <usb> up

# Terminal 1
sudo ./rx_bench --backend dpdk --eal "-l 2 -a 0000:81:00.0" --group 239.255.0.1:5001 --count 100000 --cpu 2 --fifo 10
# Terminal 2
sudo ip netns exec txns ./mcast_send --group 239.255.0.1:5001 --interface 10.88.0.1 --ttl 1 --rate 10000 --count 101000 --cpu 4
```

The DPDK backend is built and wired into `rx_bench`, and was tried on this loop; it has not been benchmarked yet.

</details>
