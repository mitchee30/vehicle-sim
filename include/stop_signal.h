#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>

namespace vsim {

// A shared "please stop" flag that sleeping threads can wait on.
//
// A sensor thread sleeps between samples. With a plain std::atomic<bool> and
// sleep_until(), a 1 Hz sensor could take a whole second to notice the stop
// request. Here the thread sleeps on a condition variable instead, so
// requestStop() wakes it immediately.
class StopSignal {
public:
    void requestStop() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stopped_.store(true);
        }
        wakeUp_.notify_all();
    }

    // Cheap check (no lock) for tight loops.
    bool stopRequested() const { return stopped_.load(std::memory_order_relaxed); }

    // Sleeps until `deadline` or until stop is requested. Returns true if
    // stop was requested.
    template <typename Clock, typename Duration>
    bool waitUntil(const std::chrono::time_point<Clock, Duration>& deadline) {
        std::unique_lock<std::mutex> lock(mutex_);
        return wakeUp_.wait_until(lock, deadline, [this] { return stopped_.load(); });
    }

private:
    std::mutex mutex_;
    std::condition_variable wakeUp_;
    std::atomic<bool> stopped_{false};
};

}  // namespace vsim
