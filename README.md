# microstructure
A study on HFT stack. Feed handler, order book, matching engine, FIX gateway, risk from scratch.

## Dependencies

Install dpdk system wide!
```bash
git clone --depth 1 --branch v26.07 https://github.com/DPDK/dpdk.git
cd dpdk
meson setup build -Dbuildtype=release -Dplatform=native
sudo ninja -C build install
sudo ldconfig
```

## Measuring the receive path in microsecond

Unpinned, normal scheduling (all values in microsecond)
```bash
./rx_bench --group 239.255.7.7:47001 --count 100000 & ./mcast_send --group 239.255.7.7:47001 --rate 10000 --count 101000
```

```bash
received 99988 measured messages
  slowest one-way message: #41567 of 99988 (7.56 us)
  sender -> us (one way):    min    1.33  p50    1.49  p90    1.59  p99    1.74  p99.9     1.95  max      7.56 us
  sender -> kernel RX stamp: min    0.47  p50    0.51  p90    0.56  p99    0.65  p99.9     0.76  max      6.49 us
  kernel RX stamp -> us:     min    0.86  p50    1.00  p90    1.09  p99    1.16  p99.9     1.27  max      1.88 us
  lost 12, reordered 0, foreign 0, truncated 0, filtered 0
```

Pinned to core 2 with `SCHED_FIFO` priority 10 (three runs)
```bash
./rx_bench --group 239.255.7.7:47001 --count 100000 --cpu 2 --fifo 10 & ./mcast_send --group 239.255.7.7:47001 --rate 10000 --count 101000 --cpu 4
```

```bash
received 99995 measured messages
  slowest one-way message: #8500 of 99995 (561.88 us)
  sender -> us (one way):    min    1.30  p50    1.46  p90    1.56  p99    1.70  p99.9     1.85  max    561.88 us
  sender -> kernel RX stamp: min    0.47  p50    0.51  p90    0.64  p99    1.28  p99.9     1.40  max      1.65 us
  kernel RX stamp -> us:     min    0.26  p50    0.96  p90    1.05  p99    1.12  p99.9     1.22  max    560.85 us
  lost 5, reordered 0, foreign 0, truncated 0, filtered 0
```

> Conclusion: So pinning alone can't tame the tail on this machine. The next
> lever is isolating the core (isolcpus/nohz_full, moving interrupts off it),
> the host profile from Bridge 8.4. DPDK or busy polling, which removes the
> wake-up, is the other.

## Hardware Loop

One type-c ethernet to laptop ethernet port.  

List they type-c port first:  
```bash
ip -br link
```

Setup a separate network namespace:  
```bash
sudo ip netns add txns
sudo ip link set <usb> netns txns
sudo ip -n txns addr add 10.88.0.1/24 dev <usb>
sudo ip -n txns link set <usb> up
```

To test:  
```bash
# Terminal 1
sudo ./rx_bench --backend dpdk --eal "-l 2 -a 0000:81:00.0" --group 239.255.0.1:5001 --count  100000 --cpu 2 --fifo 10
# Terminal 2
sudo ip netns exec txns ./mcast_send --group 239.255.0.1:5001 --interface 10.88.0.1 --ttl 1  --rate 10000 --count 101000 --cpu 4
```
