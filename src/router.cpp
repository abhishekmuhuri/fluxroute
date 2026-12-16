#include "router.hpp"

#include <algorithm>

namespace flux {
using namespace std::chrono_literals;

namespace {
using Byte = std::uint8_t;

// Ethernet puts the IP header at offset 14, which isn't word aligned.
unsigned read16(const Byte* p) {
    return (unsigned(p[0]) << 8) | p[1];
}

Ip read_ip(const Byte* p) {
    return (Ip(read16(p)) << 16) | read16(p + 2);
}

void write16(Byte* p, unsigned n) {
    p[0] = n >> 8;
    p[1] = n;
}

void write_ip(Byte* p, Ip ip) {
    write16(p, ip >> 16);
    write16(p + 2, ip);
}

Mac read_mac(const Byte* p) {
    Mac mac;
    std::copy_n(p, 6, mac.begin());
    return mac;
}

void ethernet(Frame& frame, unsigned out, const Mac& dest) {
    std::copy(dest.begin(), dest.end(), frame.begin());
    std::copy_n(router_mac[out].begin(), 6, frame.begin() + 6);
}
} // namespace

std::uint16_t checksum(std::span<const Byte> bytes) {
    unsigned sum = 0;
    for (std::size_t i = 0; i + 1 < bytes.size(); i += 2)
        sum += read16(bytes.data() + i);
    if (bytes.size() % 2) sum += bytes.back() << 8;
    while (sum >> 16) sum = (sum & 65535) + (sum >> 16);
    return static_cast<std::uint16_t>(~sum);
}

Frame arp_packet(unsigned port, Ip target, Mac dest) {
    Frame frame(42);
    ethernet(frame, port, dest);
    auto* p = frame.data();
    write16(p + 12, 0x0806);
    write16(p + 14, 1);
    write16(p + 16, 0x0800);
    p[18] = 6;
    p[19] = 4;
    write16(p + 20, dest == broadcast ? 1 : 2);
    std::copy_n(router_mac[port].begin(), 6, p + 22);
    write_ip(p + 28, gateway[port]);
    if (dest != broadcast) std::copy(dest.begin(), dest.end(), p + 32);
    write_ip(p + 38, target);
    return frame;
}

Result Router::handle_arp(unsigned in, const Frame& frame, Clock::time_point now,
                          const Send& send) {
    if (frame.size() < 42) return Result::invalid;
    const auto* p = frame.data();
    auto op = read16(p + 20);
    auto sender = read_mac(p + 22);
    Ip ip = read_ip(p + 28);
    if (read16(p + 14) != 1 || read16(p + 16) != 0x0800 || p[18] != 6 || p[19] != 4 ||
        (op != 1 && op != 2) || read_ip(p + 38) != gateway[in] || !neighbor(in, ip) ||
        sender != read_mac(p + 6) || (sender[0] & 1) || sender == Mac{} ||
        (op == 2 && read_mac(p + 32) != router_mac[in]))
        return Result::invalid;

    auto& entry = cache[in][ip & 255];
    std::vector<Frame> waiting;
    {
        std::lock_guard lock(entry.mutex);
        entry.mac = sender;
        entry.valid_until = now + 60s;
        if (entry.deadline > now) waiting.swap(entry.pending);
    }

    if (op == 1) send(in, arp_packet(in, ip, sender));
    for (auto& packet : waiting) {
        ethernet(packet, in, sender);
        send(in, packet);
    }
    return Result::arp;
}

Result Router::process(unsigned in, Frame& frame, const Routes& routes,
                       Clock::time_point now, const Send& send) {
    if (in > 1 || frame.size() < 14 || frame.size() > 1514) return Result::invalid;
    auto* p = frame.data();
    auto type = read16(p + 12);
    Mac dest = read_mac(p);
    if (dest != router_mac[in] && !(type == 0x0806 && dest == broadcast))
        return Result::invalid;
    if (type == 0x0806) return handle_arp(in, frame, now, send);
    if (type != 0x0800 || frame.size() < 34) return Result::invalid;

    auto* ip = p + 14;
    unsigned length = read16(ip + 2);
    if (ip[0] != 0x45 || length < 20 || length + 14 > frame.size() ||
        checksum({ip, 20}) != 0) return Result::invalid;
    if (ip[8] <= 1) return Result::expired;

    Ip target = read_ip(ip + 16);
    if (target == gateway[0] || target == gateway[1] || (target >> 24) == 0 ||
        (target >> 24) == 127 || (target >> 24) >= 224) return Result::no_route;
    auto route = routes.lookup(target);
    if (!route) return Result::no_route;
    auto out = route->port;
    Ip next = route->via ? route->via : target;
    if (!neighbor(out, next)) return Result::no_route;

    --ip[8];
    write16(ip + 10, 0);
    write16(ip + 10, checksum({ip, 20}));
    frame.resize(length + 14);

    auto& entry = cache[out][next & 255];
    std::unique_lock lock(entry.mutex);
    if (entry.valid_until > now) {
        auto mac = entry.mac;
        lock.unlock();
        ethernet(frame, out, mac);
        send(out, frame);
        return Result::forwarded;
    }

    if (entry.pending.size() == 8) return Result::full;
    if (entry.pending.empty()) entry.deadline = now + 3s;
    entry.pending.push_back(std::move(frame));
    if (now >= entry.retry) {
        entry.retry = now + 1s;
        lock.unlock();
        send(out, arp_packet(out, next));
    }
    return Result::pending;
}

std::size_t Router::expire(Clock::time_point now) {
    std::size_t dropped = 0;
    for (auto& link : cache) {
        for (auto& entry : link) {
            std::lock_guard lock(entry.mutex);
            if (entry.deadline <= now) {
                dropped += entry.pending.size();
                entry.pending.clear();
            }
        }
    }
    return dropped;
}
} // namespace flux
