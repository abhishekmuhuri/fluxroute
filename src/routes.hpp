#pragma once

#include <array>
#include <cstdint>
#include <istream>
#include <optional>
#include <vector>

namespace flux {

using Ip = std::uint32_t;
constexpr Ip gateway[] = {0x0a0a0001, 0x0a140001};

inline bool neighbor(unsigned port, Ip ip) {
    return (ip >> 8) == (gateway[port] >> 8) && (ip & 255) > 1 && (ip & 255) < 255;
}

struct Route {
    unsigned port;
    Ip via; // zero for a connected network
    bool operator==(const Route&) const = default;
};

class Routes {
public:
    explicit Routes(std::istream& input);
    std::optional<Route> lookup(Ip ip) const;

private:
    struct Node {
        int child[2] = {-1, -1};
        std::optional<Route> route;
    };
    std::vector<Node> nodes{1};
    void insert(Ip network, unsigned bits, Route route);
};

} // namespace flux
