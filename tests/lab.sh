#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."

if [[ $EUID != 0 || ! -c /dev/net/tun ]]; then
    echo "Run with sudo on Linux with /dev/net/tun available." >&2
    exit 1
fi
command -v ip >/dev/null
command -v ping >/dev/null
left=flux-left-$$
right=flux-right-$$
created=()
pid=
cleanup() {
    if [[ -n $pid ]]; then
        kill "$pid" 2>/dev/null || true
        wait "$pid" || true
    fi
    for ns in "${created[@]}"; do ip netns delete "$ns"; done
}
trap cleanup EXIT
trap 'exit 130' INT TERM

setup() {
    local ns=$1 port=$2 subnet=$3
    ip netns add "$ns"
    created+=("$ns")
    ip netns exec "$ns" ip tuntap add dev "$port" mode tap
    ip -n "$ns" link set lo up
    ip -n "$ns" addr add "10.$subnet.0.2/24" dev "$port"
    ip -n "$ns" link set "$port" up
    ip -n "$ns" route add default via "10.$subnet.0.1"
}

setup "$left" fr0 10
setup "$right" fr1 20
./build/fluxroute --tap "$left" "$right" 2 routes.conf &
pid=$!
for i in {1..50}; do
    kill -0 "$pid"
    if ip -n "$right" link show fr1 | grep -q LOWER_UP; then break; fi
    sleep 0.1
done

ip netns exec "$left" ping -n -c 3 -w 6 10.20.0.2
ip netns exec "$right" ping -n -c 3 -w 6 10.10.0.2
