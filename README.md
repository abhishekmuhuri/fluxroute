# FluxRoute

A C++20 IPv4 router for two Linux network namespaces. It reads Ethernet
frames from TAP devices, looks up the longest matching prefix in a binary
trie, resolves the next hop with ARP and updates the TTL and IP checksum.

```text
10.10.0.2 ── fr0 ── 10.10.0.1 [ FluxRoute ] 10.20.0.1 ── fr1 ── 10.20.0.2
```

## Build and test

On Linux, install a C++20 compiler, CMake 3.20+ and Python 3.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
./build/benchmark
```

The tests use local socket pairs and need no root access. For the TAP demo,
run `sudo ./tests/lab.sh` with iproute2, ping and `/dev/net/tun` available.
It creates two temporary namespaces, pings both ways and cleans up on exit.

## Forwarding

[Routes](routes.conf) list the destination prefix, output port
and next hop (`direct` for a connected subnet). Send the router `SIGHUP`
to reload the file. A failed reload keeps the previous table.

Packets go to bounded worker queues by destination. Each neighbor can hold
eight packets for up to three seconds while ARP resolves. The router reports
packets per second, drops and mean processing latency for ARP cache hits.

This lab uses two fixed /24 networks and a 1500-byte MTU. It drops expired
packets without sending ICMP errors and skips IPv4 options and VLAN tags.

## Benchmark

Median of five runs on Linux with a two-CPU quota, GCC 14 and a Release build.
Each run forwards two million 64-byte frames with a warm ARP cache.
These rates cover in-memory forwarding and exclude worker queues and TAP I/O.

| Threads | Million packets/s | Speedup |
| ---: | ---: | ---: |
| 1 | 8.45 | 1.00× |
| 2 | 13.35 | 1.58× |
| 4 | 15.84 | 1.88× |
| 8 | 15.56 | 1.84× |
