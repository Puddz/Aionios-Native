// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "dispatcher.hpp"
#include <chrono>
#include <thread>

namespace combat {
inline std::uint64_t timestamp() {
    using namespace std::chrono;
    return duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
}

// Start before installing callbacks. Unregister and wait for all callbacks
// before stopping. One lifetime per subscription, outside the loader lock.
template<class Sink, std::size_t N = 4096>
class Pump {
    Channel<N,Sample>& channel;
    Sink& sink;
    std::atomic<bool> stopping{}, drained{};
    std::thread worker;
    void run() {
        Dispatcher dispatcher;
        while (!stopping.load()) {
            dispatcher.drain(channel,sink);
            if constexpr (requires { sink.tick(timestamp()); }) sink.tick(timestamp());
            std::this_thread::sleep_for(std::chrono::milliseconds(3));
        }
        dispatcher.shutdown(channel,sink,timestamp());
        drained.store(true);
    }
public:
    Pump(Channel<N,Sample>& input, Sink& consumer) : channel(input), sink(consumer) {}
    bool start() {
        if (stopping.load() || worker.joinable()) return false;
        worker = std::thread([this] { run(); });
        return true;
    }
    // Process exit can bypass destructors. Leave ownership with the normal
    // stop path and never hold up termination on a blocked storage device.
    void finish_until(std::chrono::steady_clock::time_point deadline) noexcept {
        stopping.store(true);
        while (!drained.load() && std::chrono::steady_clock::now()<deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    void stop() {
        stopping.store(true);
        if (worker.joinable()) worker.join();
    }
    ~Pump() { stop(); }
};
}
