#pragma once
#include "router.hpp"
#include <algorithm>

namespace fixture {
using namespace flux;

inline Frame data(std::uint8_t host, std::uint8_t ttl = 64) {
    Frame frame(64);
    std::copy_n(router_mac[0].begin(), 6, frame.begin());
    frame[6] = 2;
    frame[11] = 2;
    frame[12] = 8;
    auto* ip = frame.data() + 14;
    ip[0] = 0x45;
    ip[3] = 50;
    ip[8] = ttl;
    ip[9] = 17;
    ip[12] = ip[13] = ip[16] = 10;
    ip[15] = 2;
    ip[17] = 20;
    ip[19] = host;
    ip[21] = 42;
    ip[23] = 43;
    ip[25] = 30;
    auto sum = checksum({ip, 20});
    ip[10] = sum >> 8;
    ip[11] = sum;
    return frame;
}

inline Frame request(std::uint8_t host) {
    auto f = arp_packet(1, gateway[1]);
    f[11] = f[27] = f[31] = host;
    return f;
}
} // namespace fixture
