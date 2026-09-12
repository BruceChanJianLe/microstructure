# Network Analysis

Debugging flow:
```bash
iPhysical link -> NIC -> kernel -> sockets -> TCP -> throughput -> CPU
```

## Identify Active Interface

```bash
ip route get 1.1.1.1
```

`1.1.1.1` is a free, public Domain Name System (DNS) service operated by
Cloudflare in partnership with APNIC.

Output:  
```
1.1.1.1 via 192.168.36.1 dev wlp99s0 src 192.168.39.35 uid 1000
    cache
```

We identify the interface as `wlp99s0`.

## Inspect Physical Network Link

```bash
sudo ethtool wlp99s0
# Alternative
iw dev wlp99s0 info          # channel, width, TX power
iw dev wlp99s0 station dump  # fuller per-link stats, incl. MCS and retries
```

## Inspect Interface Errors and Drops

```bash
ip -s link show wlp99s0
```

Focus on:
```
RX: bytes packets errors dropped
TX: bytes packets errors dropped
```

Output:  
```bash
2: wlp99s0: <BROADCAST,MULTICAST,UP,LOWER_UP> mtu 1500 qdisc noqueue state UP mode DORMANT group default qlen 1000
    link/ether ac:f2:3c:c6:72:bd brd ff:ff:ff:ff:ff:ff
    RX:   bytes  packets errors dropped  missed   mcast
    15584388356 38438319      0   80524       0       0
    TX:   bytes  packets errors dropped carrier collsns
    22393412909 39654964      0    2713       0       0
```

## Inspect NIC Statistics

NIC - Network Interface Card

```bash
sudo ethtool -S wlp99s0 2>&1 | grep -iE 'err|drop|discard|miss|fail|crc|timeout|fifo|over|under'
iw dev wlp99s0 station dump | grep -iE 'retries|failed|signal|bitrate'
```

## Analyze Linux Socket Layer

ss communicates with the kernel to summarize TCP, UDP, and other socket states.

```bash
ss -s
```

Pay attention to `TCP` or `UDP`.

Output:  
```bash
Total: 1659
TCP:   45 (estab 23, closed 7, orphaned 0, timewait 6)

Transport Total     IP        IPv6
RAW       32        0         32
UDP       49        46        3
TCP       38        34        4
INET      119       80        39
FRAG      0         0         0
```

Now inspect active TCP connections:
- t: tcp
- a: all
- n: numerical address instead of resolving hostname

```bash
ss -tan
```

## Inspect Kernel Network Counters

- a: show absolute values (totals since boot) rather than the delta since the last run.
- z: show zero-valued counters too. Normally suppressed.

```bash
nstat -az
```

Capturing two snapshot is easier for debug.  
```bash
nstat -az > /tmp/a; sleep 10; nstat -az > /tmp/b; diff /tmp/a /tmp/b
```

## Establish a Controlled Performance Baseline

To ensure that network bandwidth connection is working as expected.  

At the remote server, start a iperf3 server with port `5202`, feel free to use
to default `5201` port.  
```bash
iperf3 -s -p 5202
```

### Forward
On your laptop, the client, test your connection to the server, run:  
```bash
iperf3 -c <ip-address> -p 5202
```

Output:  
```bash
Connecting to host legion-pro7, port 5202
[  5] local 100.93.26.103 port 35494 connected to 100.99.21.2 port 5202
[ ID] Interval           Transfer     Bitrate         Retr  Cwnd
[  5]   0.00-1.00   sec  7.38 MBytes  61.8 Mbits/sec    1    288 KBytes
[  5]   1.00-2.00   sec  5.50 MBytes  46.1 Mbits/sec    0    337 KBytes
[  5]   2.00-3.00   sec  6.38 MBytes  53.5 Mbits/sec    1    261 KBytes
[  5]   3.00-4.00   sec  5.75 MBytes  48.2 Mbits/sec    0    278 KBytes
[  5]   4.00-5.00   sec  6.38 MBytes  53.5 Mbits/sec    0    288 KBytes
[  5]   5.00-6.00   sec  6.00 MBytes  50.3 Mbits/sec    0    294 KBytes
[  5]   6.00-7.00   sec  6.12 MBytes  51.4 Mbits/sec    0    308 KBytes
[  5]   7.00-8.00   sec  6.00 MBytes  50.3 Mbits/sec    1    233 KBytes
[  5]   8.00-9.00   sec  6.38 MBytes  53.5 Mbits/sec    0    271 KBytes
[  5]   9.00-10.00  sec  5.88 MBytes  49.3 Mbits/sec    0    295 KBytes
- - - - - - - - - - - - - - - - - - - - - - - - -
[ ID] Interval           Transfer     Bitrate         Retr
[  5]   0.00-10.00  sec  61.8 MBytes  51.8 Mbits/sec    3             sender
[  5]   0.00-10.02  sec  61.1 MBytes  51.2 Mbits/sec                  receiver

iperf Done.
```

### Reverse
You could also test the connection from the server to the client, run:  
```bash
iperf3 -c <ip-address> -p 5202 -R
```

Output:  
```bash
Connecting to host legion-pro7, port 5202
Reverse mode, remote host legion-pro7 is sending
[  5] local 100.93.26.103 port 48804 connected to 100.99.21.2 port 5202
[ ID] Interval           Transfer     Bitrate
[  5]   0.00-1.00   sec  17.0 MBytes   142 Mbits/sec
[  5]   1.00-2.00   sec  18.6 MBytes   156 Mbits/sec
[  5]   2.00-3.00   sec  19.0 MBytes   159 Mbits/sec
[  5]   3.00-4.00   sec  19.8 MBytes   166 Mbits/sec
[  5]   4.00-5.00   sec  19.0 MBytes   159 Mbits/sec
[  5]   5.00-6.00   sec  17.9 MBytes   150 Mbits/sec
[  5]   6.00-7.00   sec  18.9 MBytes   158 Mbits/sec
[  5]   7.00-8.00   sec  19.9 MBytes   167 Mbits/sec
[  5]   8.00-9.00   sec  19.2 MBytes   161 Mbits/sec
 [  5]   9.00-10.00  sec  18.2 MBytes   153 Mbits/sec
- - - - - - - - - - - - - - - - - - - - - - - - -
[ ID] Interval           Transfer     Bitrate         Retr
[  5]   0.00-10.02  sec   191 MBytes   160 Mbits/sec    2             sender
[  5]   0.00-10.00  sec   188 MBytes   157 Mbits/sec                  receiver

iperf Done.
```

### Bi-direction
You could also test bi-direction
```bash
iperf3 -c <ip-address> -p 5202 --bidir
```

Output:  
```bash
Connecting to host legion-pro7, port 5202
Reverse mode, remote host legion-pro7 is sending
[  5] local 100.93.26.103 port 48804 connected to 100.99.21.2 port 5202
[ ID] Interval           Transfer     Bitrate
[  5]   0.00-1.00   sec  17.0 MBytes   142 Mbits/sec
[  5]   1.00-2.00   sec  18.6 MBytes   156 Mbits/sec
[  5]   2.00-3.00   sec  19.0 MBytes   159 Mbits/sec
[  5]   3.00-4.00   sec  19.8 MBytes   166 Mbits/sec
[  5]   4.00-5.00   sec  19.0 MBytes   159 Mbits/sec
[  5]   5.00-6.00   sec  17.9 MBytes   150 Mbits/sec
[  5]   6.00-7.00   sec  18.9 MBytes   158 Mbits/sec
[  5]   7.00-8.00   sec  19.9 MBytes   167 Mbits/sec
[  5]   8.00-9.00   sec  19.2 MBytes   161 Mbits/sec
 [  5]   9.00-10.00  sec  18.2 MBytes   153 Mbits/sec
- - - - - - - - - - - - - - - - - - - - - - - - -
[ ID] Interval           Transfer     Bitrate         Retr
[  5]   0.00-10.02  sec   191 MBytes   160 Mbits/sec    2             sender
[  5]   0.00-10.00  sec   188 MBytes   157 Mbits/sec                  receiver

iperf Done.
```

### Multi TCP Connection

```bash
iperf3 -c <ip-address> -p 5202 -P 4
```

Output:  
```bash
Connecting to host legion-pro7, port 5202
[  5] local 100.93.26.103 port 48886 connected to 100.99.21.2 port 5202
[  7] local 100.93.26.103 port 48902 connected to 100.99.21.2 port 5202
[  9] local 100.93.26.103 port 48908 connected to 100.99.21.2 port 5202
[ 11] local 100.93.26.103 port 48918 connected to 100.99.21.2 port 5202
[ ID] Interval           Transfer     Bitrate         Retr  Cwnd
[  5]   0.00-1.00   sec  2.00 MBytes  16.8 Mbits/sec    0    152 KBytes
[  7]   0.00-1.00   sec  2.00 MBytes  16.8 Mbits/sec    2    103 KBytes
[  9]   0.00-1.00   sec  1.12 MBytes  9.42 Mbits/sec    1   62.4 KBytes
[ 11]   0.00-1.00   sec  1.88 MBytes  15.7 Mbits/sec    2   69.6 KBytes
[SUM]   0.00-1.00   sec  7.00 MBytes  58.6 Mbits/sec    5
- - - - - - - - - - - - - - - - - - - - - - - - -
[  5]   1.00-2.00   sec  1.75 MBytes  14.7 Mbits/sec    2    130 KBytes
[  7]   1.00-2.00   sec  1.75 MBytes  14.7 Mbits/sec    0    125 KBytes
[  9]   1.00-2.00   sec  1.12 MBytes  9.44 Mbits/sec    1   54.0 KBytes
[ 11]   1.00-2.00   sec  1.12 MBytes  9.44 Mbits/sec    0   79.1 KBytes
[SUM]   1.00-2.00   sec  5.75 MBytes  48.2 Mbits/sec    3
- - - - - - - - - - - - - - - - - - - - - - - - -
[  5]   2.00-3.00   sec  2.00 MBytes  16.8 Mbits/sec    2   73.2 KBytes
[  7]   2.00-3.00   sec  2.00 MBytes  16.8 Mbits/sec    0    137 KBytes
[  9]   2.00-3.00   sec   896 KBytes  7.34 Mbits/sec    0   63.6 KBytes
[ 11]   2.00-3.00   sec  1.12 MBytes  9.44 Mbits/sec    1   63.6 KBytes
[SUM]   2.00-3.00   sec  6.00 MBytes  50.3 Mbits/sec    3
- - - - - - - - - - - - - - - - - - - - - - - - -
[  5]   3.00-4.00   sec  1.50 MBytes  12.6 Mbits/sec    0   83.9 KBytes
[  7]   3.00-4.00   sec  2.38 MBytes  19.9 Mbits/sec    0    142 KBytes
[  9]   3.00-4.00   sec  1.38 MBytes  11.5 Mbits/sec    0   74.4 KBytes
[ 11]   3.00-4.00   sec  1.12 MBytes  9.44 Mbits/sec    0   77.9 KBytes
[SUM]   3.00-4.00   sec  6.38 MBytes  53.5 Mbits/sec    0
- - - - - - - - - - - - - - - - - - - - - - - - -
[  5]   4.00-5.00   sec  1.12 MBytes  9.44 Mbits/sec    0   93.5 KBytes
[  7]   4.00-5.00   sec  2.25 MBytes  18.9 Mbits/sec    1    101 KBytes
[  9]   4.00-5.00   sec  1.12 MBytes  9.44 Mbits/sec    0   85.1 KBytes
[ 11]   4.00-5.00   sec  1.25 MBytes  10.5 Mbits/sec    0   83.9 KBytes
[SUM]   4.00-5.00   sec  5.75 MBytes  48.2 Mbits/sec    1
- - - - - - - - - - - - - - - - - - - - - - - - -
[  5]   5.00-6.00   sec  1.75 MBytes  14.7 Mbits/sec    0    104 KBytes
[  7]   5.00-6.00   sec  1.75 MBytes  14.7 Mbits/sec    1   86.3 KBytes
[  9]   5.00-6.00   sec  1.38 MBytes  11.5 Mbits/sec    1   72.0 KBytes
[ 11]   5.00-6.00   sec  1.62 MBytes  13.6 Mbits/sec    0   93.5 KBytes
[SUM]   5.00-6.00   sec  6.50 MBytes  54.5 Mbits/sec    2
- - - - - - - - - - - - - - - - - - - - - - - - -
[  5]   6.00-7.00   sec  1.75 MBytes  14.7 Mbits/sec    0    115 KBytes
[  7]   6.00-7.00   sec  1.50 MBytes  12.6 Mbits/sec    0   95.9 KBytes
[  9]   6.00-7.00   sec  1.25 MBytes  10.5 Mbits/sec    0   83.9 KBytes
[ 11]   6.00-7.00   sec  1.62 MBytes  13.6 Mbits/sec    0    104 KBytes
[SUM]   6.00-7.00   sec  6.12 MBytes  51.4 Mbits/sec    0
- - - - - - - - - - - - - - - - - - - - - - - - -
[  5]   7.00-8.00   sec  1.75 MBytes  14.7 Mbits/sec    0    125 KBytes
[  7]   7.00-8.00   sec  1.62 MBytes  13.6 Mbits/sec    0    104 KBytes
[  9]   7.00-8.00   sec  1.12 MBytes  9.44 Mbits/sec    1   63.6 KBytes
[ 11]   7.00-8.00   sec  1.50 MBytes  12.6 Mbits/sec    0    114 KBytes
[SUM]   7.00-8.00   sec  6.00 MBytes  50.3 Mbits/sec    1
- - - - - - - - - - - - - - - - - - - - - - - - -
[  5]   8.00-9.00   sec  2.25 MBytes  18.9 Mbits/sec    0    136 KBytes
[  7]   8.00-9.00   sec  1.50 MBytes  12.6 Mbits/sec    1   88.7 KBytes
[  9]   8.00-9.00   sec  1.00 MBytes  8.40 Mbits/sec    1   52.8 KBytes
[ 11]   8.00-9.00   sec  2.00 MBytes  16.8 Mbits/sec    1   87.5 KBytes
[SUM]   8.00-9.00   sec  6.75 MBytes  56.7 Mbits/sec    3
- - - - - - - - - - - - - - - - - - - - - - - - -
[  5]   9.00-10.00  sec  2.25 MBytes  18.8 Mbits/sec    1    101 KBytes
[  7]   9.00-10.00  sec  1.50 MBytes  12.6 Mbits/sec    0    102 KBytes
[  9]   9.00-10.00  sec   896 KBytes  7.33 Mbits/sec    0   62.4 KBytes
[ 11]   9.00-10.00  sec  1.50 MBytes  12.6 Mbits/sec    0    108 KBytes
[SUM]   9.00-10.00  sec  6.12 MBytes  51.3 Mbits/sec    1
- - - - - - - - - - - - - - - - - - - - - - - - -
[ ID] Interval           Transfer     Bitrate         Retr
[  5]   0.00-10.00  sec  18.1 MBytes  15.2 Mbits/sec    5             sender
[  5]   0.00-10.05  sec  17.8 MBytes  14.8 Mbits/sec                  receiver
[  7]   0.00-10.00  sec  18.2 MBytes  15.3 Mbits/sec    5             sender
[  7]   0.00-10.05  sec  17.9 MBytes  14.9 Mbits/sec                  receiver
[  9]   0.00-10.00  sec  11.2 MBytes  9.44 Mbits/sec    5             sender
[  9]   0.00-10.05  sec  11.1 MBytes  9.29 Mbits/sec                  receiver
[ 11]   0.00-10.00  sec  14.8 MBytes  12.4 Mbits/sec    4             sender
[ 11]   0.00-10.05  sec  14.5 MBytes  12.1 Mbits/sec                  receiver
[SUM]   0.00-10.00  sec  62.4 MBytes  52.3 Mbits/sec   19             sender
[SUM]   0.00-10.05  sec  61.2 MBytes  51.1 Mbits/sec                  receiver

iperf Done.
```

## Correlate Network Performance With CPU

Use top or mpstat to verify if CPU is the bottle neck:

```bash
top
```

```bash
mpstat -P ALL 1
```
