#pragma once

#include "routes.hpp"

#include <chrono>
#include <functional>
#include <mutex>
#include <span>

namespace flux {

using Mac = std::array<std::uint8_t, 6>;
using Frame = std::vector<std::uint8_t>;
using Clock = std::chrono::steady_clock;
using Send = std::function<void(unsigned, const Frame&)>;
constexpr Mac router_mac[] = {{2, 0, 0, 0, 10, 1}, {2, 0, 0, 0, 20, 1}};
constexpr Mac broadcast = {255, 255, 255, 255, 255, 255};

std::uint16_t checksum(std::span<const std::uint8_t> bytes);
Frame arp_packet(unsigned port, Ip target, Mac dest = broadcast);

enum class Result { forwarded, arp, pending, invalid, expired, no_route, full };

class Router {
public:
    Result process(unsigned in, Frame& frame, const Routes& routes,
                   Clock::time_point now, const Send& send);
    std::size_t expire(Clock::time_point now);

private:
    struct Entry {
        std::mutex mutex;
        Mac mac{};
        Clock::time_point valid_until{}, retry{}, deadline{};
        std::vector<Frame> pending;
    };
    // The two /24 links give each neighbor a fixed slot and its own lock.
    Entry cache[2][256];
    Result handle_arp(unsigned in, const Frame& frame, Clock::time_point now, const Send& send);
};
} // namespace flux
