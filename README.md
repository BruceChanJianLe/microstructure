# microstructure

A low-latency market data pipeline in C++20, from the network card to a lock-free consumer: it receives redundant exchange feeds, recovers lost packets and builds live order books.

<p align="center"><img src="docs/architecture.svg" alt="itch_publish sends feeds A and B over multicast to md_feed: PacketSource, Sequencer, BookBuilder, then SPSC rings to consumers; gaps are recovered over unicast (R)" width="100%"></p>

## Highlights

- **Network.** One `PacketSource` interface over kernel UDP (with kernel receive timestamps) and DPDK kernel bypass. Receive latency measured at p50 1.46 µs on loopback multicast.
- **Feed handler, A/B/R.** Two redundant multicast feeds, first copy wins. Sequence gaps are recovered over a unicast re-request channel. Heartbeats, end of session and stale books are handled. The sequencer is checked against an independent Python reference model (15 golden cases and 1,200 randomised streams), and end-to-end tests inject loss, duplication and delay on real sockets.
- **Lock-free ring.** A single-producer, single-consumer ring with acquire/release ordering and cache-line separated indices. When a consumer falls behind, it gets the latest price for each symbol instead of a backlog.
- **Latency discipline.** No allocation after start-up (enforced by a test), object pools, huge pages, CPU pinning, and Google Benchmark microbenchmarks.

## Numbers

Loopback on one Linux host, release build, threads not pinned. 100,000 messages at 10,000/s over 4 symbols, with each feed losing 2% of packets at different points:

| Hop | p50 | p99 | p99.9 |
| --- | --- | --- | --- |
| feed thread → consumer (through the ring) | 0.25 µs | 0.46 µs | 0.57 µs |
| publisher → consumer (end to end) | 2.80 µs | 4.20 µs | 147 µs |
| publisher → kernel | 1.12 µs | 2.04 µs | 2.49 µs |

All 100,000 messages were delivered with no loss: every packet one feed dropped arrived on the other.

## Build and test

Requires CMake 3.25+, a C++20 compiler and Linux. DPDK is optional; it is used when `pkg-config` finds `libdpdk`.

```bash
cmake --workflow --preset release   # configure, build and run the tests
make verify                         # release, then ASan, then TSan
```

## Run it

```bash
# Terminal 1: the feed handler, listening on feeds A and B with recovery on port 47060
./build/release/tools/md_feed --group-a 239.255.7.30:47050 --group-b 239.255.7.31:47051 --rerequest 47060

# Terminal 2: a synthetic market, dropping 50 packets on each feed at different points
./build/release/tools/itch_publish --group-a 239.255.7.30:47050 --group-b 239.255.7.31:47051 \
  --rerequest 47060 --rate 10000 --count 100000 --drop-a 50 --phase-a 10 --drop-b 50 --phase-b 25
```

## Layout

| Module | What it holds |
| --- | --- |
| `common` | clocks, CPU pinning, huge pages, latency recording |
| `core` | SPSC ring, object pool, arena, order store, price levels |
| `net` | `PacketSource` with the kernel UDP and DPDK backends, UDP framing |
| `md` | ITCH and MoldUDP64 decoding, sequencer, order books, feed handler |
| `tools` | `itch_publish`, `md_feed`, `rx_bench`, `mcast_send` |
