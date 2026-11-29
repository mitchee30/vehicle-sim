#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <memory>
#include <thread>
#include <vector>

#include "ring_buffer.h"

using namespace vsim;
using namespace std::chrono_literals;

TEST(RingBufferTest, ZeroCapacityIsRejected) { EXPECT_THROW(RingBuffer<int>(0), std::invalid_argument); }

TEST(RingBufferTest, FirstInFirstOut) {
    RingBuffer<int> buffer(4);
    EXPECT_EQ(buffer.push(1), PushResult::Accepted);
    EXPECT_EQ(buffer.push(2), PushResult::Accepted);
    EXPECT_EQ(buffer.push(3), PushResult::Accepted);
    EXPECT_EQ(buffer.size(), 3u);
    EXPECT_EQ(buffer.pop(0ms), 1);
    EXPECT_EQ(buffer.pop(0ms), 2);
    EXPECT_EQ(buffer.pop(0ms), 3);
    EXPECT_EQ(buffer.size(), 0u);
}

TEST(RingBufferTest, FullBufferDropsTheOldest) {
    RingBuffer<int> buffer(3);
    buffer.push(1);
    buffer.push(2);
    buffer.push(3);
    EXPECT_EQ(buffer.push(4), PushResult::AcceptedDroppedOldest);  // 1 is gone
    EXPECT_EQ(buffer.push(5), PushResult::AcceptedDroppedOldest);  // 2 is gone
    EXPECT_EQ(buffer.dropped(), 2u);
    EXPECT_EQ(buffer.size(), 3u);
    EXPECT_EQ(buffer.pop(0ms), 3);
    EXPECT_EQ(buffer.pop(0ms), 4);
    EXPECT_EQ(buffer.pop(0ms), 5);
}

TEST(RingBufferTest, WrapsAroundManyTimes) {
    RingBuffer<int> buffer(3);
    for (int i = 0; i < 1000; ++i) {
        ASSERT_EQ(buffer.push(i), PushResult::Accepted);
        ASSERT_EQ(buffer.pop(0ms), i);
    }
    EXPECT_EQ(buffer.dropped(), 0u);
    EXPECT_EQ(buffer.highWater(), 1u);
}

TEST(RingBufferTest, HighWaterMarkRemembersTheMaximum) {
    RingBuffer<int> buffer(10);
    for (int i = 0; i < 6; ++i) buffer.push(i);
    for (int i = 0; i < 6; ++i) buffer.pop(0ms);
    buffer.push(99);
    EXPECT_EQ(buffer.highWater(), 6u);
}

TEST(RingBufferTest, PopTimesOutWhenEmpty) {
    RingBuffer<int> buffer(4);
    const auto start = std::chrono::steady_clock::now();
    EXPECT_FALSE(buffer.pop(30ms));
    EXPECT_GE(std::chrono::steady_clock::now() - start, 25ms);
}

TEST(RingBufferTest, PopWakesUpWhenAnItemArrives) {
    RingBuffer<int> buffer(4);
    std::thread producer([&] {
        std::this_thread::sleep_for(20ms);
        buffer.push(42);
    });
    const auto start = std::chrono::steady_clock::now();
    const auto item = buffer.pop(5s);  // would take 5 s if the wake-up were missed
    producer.join();
    EXPECT_EQ(item, 42);
    EXPECT_LT(std::chrono::steady_clock::now() - start, 2s);
}

TEST(RingBufferTest, CloseWakesABlockedConsumer) {
    RingBuffer<int> buffer(4);
    std::thread closer([&] {
        std::this_thread::sleep_for(20ms);
        buffer.close();
    });
    const auto start = std::chrono::steady_clock::now();
    EXPECT_FALSE(buffer.pop(5s));
    closer.join();
    EXPECT_LT(std::chrono::steady_clock::now() - start, 2s);
}

TEST(RingBufferTest, ClosedBufferStillDeliversQueuedItems) {
    RingBuffer<int> buffer(4);
    buffer.push(1);
    buffer.push(2);
    buffer.close();
    EXPECT_TRUE(buffer.closed());
    EXPECT_EQ(buffer.push(3), PushResult::Closed);  // rejected
    EXPECT_EQ(buffer.pop(0ms), 1);
    EXPECT_EQ(buffer.pop(0ms), 2);
    EXPECT_FALSE(buffer.pop(0ms));
}

TEST(RingBufferTest, WorksWithMoveOnlyTypes) {
    RingBuffer<std::unique_ptr<int>> buffer(2);
    buffer.push(std::make_unique<int>(7));
    const auto item = buffer.pop(0ms);
    ASSERT_TRUE(item);
    EXPECT_EQ(**item, 7);
}

TEST(RingBufferTest, ManyProducersLoseNothingWhenThereIsRoom) {
    constexpr int kProducers = 4;
    constexpr int kPerProducer = 5000;
    RingBuffer<int> buffer(kProducers * kPerProducer);  // big enough: no drops
    std::vector<std::thread> producers;
    for (int p = 0; p < kProducers; ++p) {
        producers.emplace_back([&buffer, p] {
            for (int i = 0; i < kPerProducer; ++i) buffer.push(p * kPerProducer + i);
        });
    }
    for (auto& t : producers) t.join();

    std::vector<bool> seen(kProducers * kPerProducer, false);
    while (const auto item = buffer.pop(0ms)) {
        ASSERT_FALSE(seen[static_cast<std::size_t>(*item)]) << "duplicate " << *item;
        seen[static_cast<std::size_t>(*item)] = true;
    }
    for (std::size_t i = 0; i < seen.size(); ++i) {
        ASSERT_TRUE(seen[i]) << "missing " << i;
    }
    EXPECT_EQ(buffer.dropped(), 0u);
}

TEST(RingBufferTest, ConcurrentProducerAndConsumerAccountForEveryItem) {
    // With a tiny buffer some items are dropped - but every item is either
    // received or counted as dropped, and received items stay in order.
    constexpr int kItems = 50000;
    RingBuffer<int> buffer(8);
    std::atomic<bool> done{false};
    int received = 0;
    int last = -1;
    bool ordered = true;

    std::thread consumer([&] {
        for (;;) {
            const auto item = buffer.pop(10ms);
            if (item) {
                ++received;
                ordered = ordered && *item > last;
                last = *item;
            } else if (done) {
                break;
            }
        }
    });
    for (int i = 0; i < kItems; ++i) buffer.push(i);
    done = true;
    consumer.join();

    EXPECT_TRUE(ordered);
    EXPECT_EQ(static_cast<std::uint64_t>(received) + buffer.dropped(), static_cast<std::uint64_t>(kItems));
}
