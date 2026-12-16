#include "routes.hpp"

#include <arpa/inet.h>
#include <charconv>
#include <sstream>
#include <stdexcept>
#include <string>

namespace flux {
namespace {
Ip parse_ip(const std::string& text) {
    in_addr addr{};
    if (inet_pton(AF_INET, text.c_str(), &addr) != 1)
        throw std::invalid_argument("bad IPv4 address");
    return ntohl(addr.s_addr);
}

unsigned parse_number(const std::string& s, unsigned max) {
    unsigned n;
    auto end = s.data() + s.size();
    auto [p, ec] = std::from_chars(s.data(), end, n);
    if (ec != std::errc{} || p != end || n > max)
        throw std::invalid_argument("number out of range");
    return n;
}
} // namespace

Routes::Routes(std::istream& input) {
    unsigned line_no = 0;
    std::string line;
    while (std::getline(input, line)) {
        ++line_no;
        std::istringstream row(line.substr(0, line.find('#')));
        std::string cidr, port, hop, extra;
        if (!(row >> cidr)) continue;
        try {
            auto slash = cidr.find('/');
            if (slash == std::string::npos || !(row >> port >> hop) || row >> extra)
                throw std::invalid_argument("expected prefix, port and next hop");
            Ip network = parse_ip(cidr.substr(0, slash));
            unsigned bits = parse_number(cidr.substr(slash + 1), 32);
            Ip mask = bits == 0 ? 0 : 0xffffffffu << (32 - bits);
            if ((network & mask) != network) throw std::invalid_argument("host bits set");
            unsigned out = parse_number(port, 1);
            Ip via = 0;
            if (hop == "direct") {
                if (bits < 24 || (network >> 8) != (gateway[out] >> 8))
                    throw std::invalid_argument("direct route outside port subnet");
            } else {
                via = parse_ip(hop);
                if (!neighbor(out, via)) throw std::invalid_argument("invalid next hop");
            }
            insert(network, bits, {out, via});
        } catch (const std::invalid_argument& e) {
            throw std::runtime_error("line " + std::to_string(line_no) + ": " + e.what());
        }
    }
    if (!input.eof()) throw std::runtime_error("cannot read route table");
}

void Routes::insert(Ip network, unsigned bits, Route route) {
    int node = 0;
    for (unsigned i = 0; i < bits; ++i) {
        unsigned bit = (network >> (31 - i)) & 1;
        if (nodes[node].child[bit] == -1) {
            nodes[node].child[bit] = static_cast<int>(nodes.size());
            nodes.emplace_back();
        }
        node = nodes[node].child[bit];
    }
    if (nodes[node].route) throw std::invalid_argument("duplicate route");
    nodes[node].route = route;
}

std::optional<Route> Routes::lookup(Ip ip) const {
    int node = 0;
    auto best = nodes[0].route;
    for (int i = 31; i >= 0; --i) {
        node = nodes[node].child[(ip >> i) & 1];
        if (node == -1) break;
        if (nodes[node].route) best = nodes[node].route;
    }
    return best;
}
} // namespace flux
