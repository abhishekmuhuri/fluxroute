#include "frames.hpp"

#include <barrier>
#include <iostream>
#include <sstream>
#include <thread>

using namespace flux;

namespace {
constexpr int packets = 2'000'000;

double trial(int workers) {
    Router router;
    std::istringstream input("10.20.0.0/24 1 direct");
    Routes routes(input);
    std::vector<Frame> samples;
    for (int i = 2; i < 254; ++i) {
        auto arp = fixture::request(i);
        router.process(1, arp, routes, Clock::now(), [](unsigned, const Frame&) {});
        samples.push_back(fixture::data(i));
    }

    Clock::time_point start, finish;
    std::barrier ready(workers, [&]() noexcept { start = Clock::now(); });
    std::barrier done(workers, [&]() noexcept { finish = Clock::now(); });
    std::vector<std::jthread> threads;
    for (int id = 0; id < workers; ++id) {
        threads.emplace_back([&, id] {
            Frame packet(64);
            int received = 0;
            Send verify = [&](unsigned out, const Frame& f) {
                if (out == 1 && f[5] == f[33] && f[22] == 63) ++received;
            };
            ready.arrive_and_wait();
            for (int i = id; i < packets; i += workers) {
                packet = samples[i % samples.size()];
                router.process(0, packet, routes, Clock::now(), verify);
            }
            done.arrive_and_wait();
            if (received != (packets + workers - 1 - id) / workers) std::abort();
        });
    }
    threads.clear(); // join before reading the clock
    return packets / std::chrono::duration<double>(finish - start).count();
}
} // namespace

int main() {
    std::cout << "In-memory forwarding, 64-byte frames, warm ARP cache\n";
    double baseline = 0;
    for (int workers : {1, 2, 4, 8}) {
        std::vector<double> runs;
        for (int i = 0; i < 5; ++i) runs.push_back(trial(workers));
        std::sort(runs.begin(), runs.end());
        double median = runs[2];
        if (!baseline) baseline = median;
        std::cout << workers << " threads  " << static_cast<long>(median)
                  << " packets/s  " << median / baseline << "x\n";
    }
}
