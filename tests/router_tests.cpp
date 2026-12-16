#include "frames.hpp"
#include <iostream>
#include <sstream>
#include <stdexcept>

using namespace flux;
using namespace std::chrono_literals;

void check(bool test, const char* message) {
    if (!test) throw std::runtime_error(message);
}

void prefixes() {
    std::istringstream input("0.0.0.0/0 0 10.10.0.4\n10.20.0.0/24 1 direct\n"
                             "10.20.0.2/32 0 10.10.0.5\n");
    Routes routes(input);
    check(routes.lookup(0xc0000201) == Route{0, 0x0a0a0004}, "default");
    check(routes.lookup(0x0a140003) == Route{1, 0}, "connected");
    check(routes.lookup(0x0a140002) == Route{0, 0x0a0a0005}, "host route");

    for (auto line : {"0.0.0.0/33 0 direct", "10.10.0.1/24 0 direct",
                      "0.0.0.0/0 0 10.20.0.4", "10.20.0.0/24 2 direct",
                      "10.10.0.0/24 0 direct\n10.10.0.0/24 0 direct"}) {
        std::istringstream bad(line);
        try {
            Routes invalid(bad);
        } catch (const std::runtime_error&) {
            continue;
        }
        throw std::runtime_error("accepted invalid routes");
    }
}

int main() try {
    prefixes();
    Router router;
    std::istringstream input("10.20.0.0/24 1 direct");
    Routes routes(input);
    auto now = Clock::now();
    std::vector<Frame> sent;
    auto process = [&](Frame f, unsigned port = 0) {
        return router.process(port, f, routes, now, [&](unsigned out, const Frame& output) {
            check(out == 1, "wrong port");
            sent.push_back(output);
        });
    };

    for (int n = 0; n < 64; ++n) {
        auto f = fixture::data(2);
        f.resize(n);
        check(process(f) == Result::invalid, "truncated frame");
    }
    auto bad = fixture::data(2);
    bad[24] ^= 1;
    check(process(bad) == Result::invalid, "checksum");
    check(process(fixture::data(2, 1)) == Result::expired, "TTL");
    check(process(fixture::data(1)) == Result::no_route, "local delivery");
    auto arp = fixture::request(2);
    arp[27] = 3;
    check(process(arp, 1) == Result::invalid, "mismatched ARP sender");
    check(sent.empty(), "unexpected output");

    for (int i = 0; i < 8; ++i)
        check(process(fixture::data(2)) == Result::pending, "buffer on miss");
    check(sent.size() == 1 && sent[0] == arp_packet(1, gateway[1] + 1), "ARP rate limit");
    check(process(fixture::data(2)) == Result::full, "queue bound");
    check(process(fixture::request(2), 1) == Result::arp, "ARP request");
    check(sent.size() == 10 && sent.back()[22] == 63, "release waiting frames");
    check(process(fixture::data(2)) == Result::forwarded, "cache hit");
    now += 61s;
    check(process(fixture::data(2)) == Result::pending, "cache timeout");
    check(router.expire(now + 4s) == 1, "pending timeout");
    std::cout << "Forwarding tests passed\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
