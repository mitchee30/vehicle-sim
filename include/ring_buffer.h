#pragma once
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <vector>

namespace vsim {

enum class PushResult {
    Accepted,              // stored, nothing lost
    AcceptedDroppedOldest, // stored, but the buffer was full so the oldest item was discarded
    Closed,                // not stored: the buffer is closed
};

// A fixed-capacity, thread-safe FIFO queue for many producers and one or more
// consumers.
//
// * push() never blocks. A sensor must keep its sampling rate even if the
//   consumer falls behind, so when the buffer is full the OLDEST item is
//   overwritten ("drop-oldest"): in a vehicle a fresh reading is worth more
//   than a stale one. Drops are counted, never silent.
// * pop() blocks until an item arrives (no busy-waiting: the consumer sleeps
//   on a condition variable and push() wakes it), a timeout expires, or the
//   buffer is closed.
// * close() wakes every waiting consumer. Items already queued can still be
//   popped; after that pop() returns nullopt. This gives a clean shutdown:
//   stop the producers, close, let the consumer drain the rest.
//
// The storage is one vector allocated up front and used as a circle: head_ is
// the oldest item, the next free slot is (head_ + count_) % capacity. No
// allocation happens while running, and both ends are O(1) (the vector +
// erase(begin()) this replaces was O(n) per pop and grew without limit).
template <typename T>
class RingBuffer {
public:
    explicit RingBuffer(std::size_t capacity) : slots_(capacity) {
        if (capacity == 0) {
            throw std::invalid_argument("RingBuffer capacity must be at least 1");
        }
    }

    RingBuffer(const RingBuffer&) = delete;
    RingBuffer& operator=(const RingBuffer&) = delete;

    PushResult push(T item) {
        bool overwrote = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (closed_) {
                return PushResult::Closed;
            }
            if (count_ == slots_.size()) {
                head_ = (head_ + 1) % slots_.size();  // forget the oldest...
                --count_;
                ++dropped_;
                overwrote = true;
            }
            slots_[(head_ + count_) % slots_.size()] = std::move(item);  // ...its slot is the free one
            ++count_;
            highWater_ = std::max(highWater_, count_);
        }
        // Notify after unlocking, so the woken consumer can take the lock at once.
        notEmpty_.notify_one();
        return overwrote ? PushResult::AcceptedDroppedOldest : PushResult::Accepted;
    }

    // Waits up to `timeout` for an item. Returns nullopt if none arrived, or
    // if the buffer is closed and empty.
    std::optional<T> pop(std::chrono::milliseconds timeout) {
        std::unique_lock<std::mutex> lock(mutex_);
        // The predicate is re-checked after every wake-up, which also guards
        // against spurious wake-ups.
        notEmpty_.wait_for(lock, timeout, [this] { return count_ > 0 || closed_; });
        if (count_ == 0) {
            return std::nullopt;
        }
        T item = std::move(slots_[head_]);
        head_ = (head_ + 1) % slots_.size();
        --count_;
        return item;
    }

    void close() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            closed_ = true;
        }
        notEmpty_.notify_all();
    }

    std::size_t capacity() const { return slots_.size(); }

    std::size_t size() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return count_;
    }

    bool closed() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return closed_;
    }

    // Items overwritten because the buffer was full.
    std::uint64_t dropped() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return dropped_;
    }

    // Largest number of items ever queued at once - shows how close the
    // buffer came to overflowing, i.e. whether the capacity is right.
    std::size_t highWater() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return highWater_;
    }

private:
    mutable std::mutex mutex_;
    std::condition_variable notEmpty_;
    std::vector<T> slots_;
    std::size_t head_ = 0;
    std::size_t count_ = 0;
    std::size_t highWater_ = 0;
    std::uint64_t dropped_ = 0;
    bool closed_ = false;
};

}  // namespace vsim
