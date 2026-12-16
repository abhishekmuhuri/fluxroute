#include "router.hpp"

#include <atomic>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <string_view>
#include <charconv>
#include <deque>
#include <fstream>
#include <iostream>
#include <memory>
#include <system_error>
#include <thread>

#include <fcntl.h>
#include <linux/if.h>
#include <linux/if_tun.h>
#include <poll.h>
#include <sched.h>
#include <sys/ioctl.h>
#include <unistd.h>

using namespace flux;
using namespace std::chrono_literals;

namespace {
volatile std::sig_atomic_t running = 1, reload = 0;

void signal_handler(int signal) {
    if (signal == SIGHUP) reload = 1;
    else running = 0;
}

int number(std::string_view arg) {
    int value;
    auto end = arg.data() + arg.size();
    auto [ptr, ec] = std::from_chars(arg.data(), end, value);
    if (ec != std::errc{} || ptr != end || value < 0)
        throw std::invalid_argument("expected a nonnegative integer");
    return value;
}

int checked(int value, const char* name) {
    if (value < 0) throw std::system_error(errno, std::generic_category(), name);
    return value;
}

int open_tap(const std::string& name, unsigned port) {
    if (name.empty() || name.find('/') != std::string::npos)
        throw std::invalid_argument("expected a network namespace name");

    int original = checked(open("/proc/self/ns/net", O_RDONLY), "current namespace");
    int ns = checked(open(("/var/run/netns/" + name).c_str(), O_RDONLY), "lab namespace");
    checked(setns(ns, CLONE_NEWNET), "enter lab namespace");
    int fd = checked(open("/dev/net/tun", O_RDWR | O_NONBLOCK | O_CLOEXEC), "open TAP");
    ifreq request{};
    request.ifr_flags = IFF_TAP | IFF_NO_PI;
    std::snprintf(request.ifr_name, IFNAMSIZ, "fr%u", port);
    checked(ioctl(fd, TUNSETIFF, &request), "attach TAP");
    checked(setns(original, CLONE_NEWNET), "restore namespace");
    close(original);
    close(ns);
    return fd;
}

std::shared_ptr<const Routes> load(const char* path) {
    std::ifstream file(path);
    if (!file) throw std::runtime_error("cannot open route file");
    return std::make_shared<Routes>(file);
}

struct Stats {
    std::atomic<unsigned long> forwarded{0}, dropped{0}, arp{0};
    std::atomic<unsigned long> latency_us{0}, hits{0};
    void report(double seconds) {
        auto count = forwarded.exchange(0);
        auto elapsed = latency_us.exchange(0);
        auto samples = hits.exchange(0);
        std::cerr << static_cast<unsigned long>(count / seconds) << " packets/s, "
                  << arp.exchange(0) << " ARP sent, " << dropped.exchange(0)
                  << " dropped, " << (samples ? elapsed / samples : 0) << " us mean (ARP hits)\n";
    }
};

struct Packet {
    unsigned port;
    Frame frame;
    Clock::time_point arrived;
    std::shared_ptr<const Routes> routes;
};

class Worker {
public:
    Worker(Router& router, Stats& stats, std::array<int, 2> ports)
        : router(router), stats(stats), ports(ports), thread([this] { run(); }) {}

    ~Worker() {
        {
            std::lock_guard lock(mutex);
            done = true;
        }
        ready.notify_one();
        thread.join();
    }

    void push(Packet packet) {
        {
            std::lock_guard lock(mutex);
            if (queue.size() >= 1024) {
                ++stats.dropped;
                return;
            }
            queue.push_back(std::move(packet));
        }
        ready.notify_one();
    }

private:
    Router& router;
    Stats& stats;
    std::array<int, 2> ports;
    std::mutex mutex;
    std::condition_variable ready;
    std::deque<Packet> queue;
    bool done = false;
    std::thread thread;

    void run() {
        std::deque<Packet> batch;
        Send send = [this](unsigned out, const Frame& f) {
            if (write(ports[out], f.data(), f.size()) != static_cast<ssize_t>(f.size()))
                ++stats.dropped;
            else if (f[13] == 6) ++stats.arp;
            else ++stats.forwarded;
        };
        for (;;) {
            {
                std::unique_lock lock(mutex);
                ready.wait(lock, [&] { return done || !queue.empty(); });
                if (queue.empty()) return;
                batch.swap(queue);
            }
            for (auto& packet : batch) {
                auto result = router.process(packet.port, packet.frame, *packet.routes,
                                             Clock::now(), send);
                if (result == Result::forwarded) {
                    auto delay = Clock::now() - packet.arrived;
                    stats.latency_us += std::chrono::duration_cast<std::chrono::microseconds>(delay).count();
                    ++stats.hits;
                } else if (result != Result::arp && result != Result::pending) {
                    ++stats.dropped;
                }
            }
            batch.clear();
        }
    }
};

void route(std::array<int, 2> ports, unsigned count, const char* path) {
    auto routes = load(path);
    Router router;
    Stats stats;
    std::vector<std::unique_ptr<Worker>> workers;
    for (unsigned i = 0; i < count; ++i)
        workers.push_back(std::make_unique<Worker>(router, stats, ports));

    pollfd fds[] = {{ports[0], POLLIN, 0}, {ports[1], POLLIN, 0}};
    auto last = Clock::now();
    std::cerr << "ready with " << count << " workers\n";
    while (running) {
        if (reload) {
            reload = 0;
            try {
                routes = load(path);
                std::cerr << "routes reloaded\n";
            } catch (const std::exception& e) {
                std::cerr << "keeping old routes: " << e.what() << '\n';
            }
        }
        int n = poll(fds, 2, 100);
        if (n < 0 && errno == EINTR) continue;
        checked(n, "poll");
        for (unsigned port = 0; port < 2; ++port) {
            if (fds[port].revents & (POLLHUP | POLLERR | POLLNVAL))
                throw std::runtime_error("port unavailable");
            if (!(fds[port].revents & POLLIN)) continue;
            for (int i = 0; i < 32; ++i) {
                std::uint8_t buffer[2048];
                auto size = read(ports[port], buffer, sizeof(buffer));
                if (size < 0 && (errno == EAGAIN || errno == EINTR)) break;
                if (size <= 0) throw std::runtime_error("port read failed");

                // Keep packets for the same destination on the same FIFO.
                unsigned key = port;
                if (size >= 34 && buffer[12] == 8 && buffer[13] == 0)
                    key = (buffer[32] << 8) | buffer[33];
                workers[key % count]->push({port, Frame(buffer, buffer + size), Clock::now(), routes});
            }
        }
        auto now = Clock::now();
        if (now - last >= 1s) {
            stats.dropped += router.expire(now);
            stats.report(std::chrono::duration<double>(now - last).count());
            last = now;
        }
    }
}
} // namespace

int main(int argc, char** argv) try {
    if (argc != 6 || (std::string_view(argv[1]) != "--tap" && std::string_view(argv[1]) != "--fds")) {
        std::cerr << "usage: fluxroute --tap NS_A NS_B WORKERS ROUTES\n"
                     "       fluxroute --fds FD_A FD_B WORKERS ROUTES\n";
        return 1;
    }
    int count = number(argv[4]);
    if (count < 1 || count > 64) throw std::invalid_argument("expected 1-64 workers");
    std::array<int, 2> ports;
    for (unsigned i = 0; i < 2; ++i) {
        if (std::string_view(argv[1]) == "--tap") ports[i] = open_tap(argv[i + 2], i);
        else {
            ports[i] = number(argv[i + 2]);
            checked(fcntl(ports[i], F_SETFL, O_NONBLOCK), "set nonblocking mode");
        }
    }
    std::signal(SIGINT, signal_handler);
    std::signal(SIGTERM, signal_handler);
    std::signal(SIGHUP, signal_handler);
    route(ports, count, argv[5]);
    for (int fd : ports) close(fd);
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
