#include <gtest/gtest.h>

#include "latency_histogram.h"

using namespace vsim;

TEST(LatencyHistogramTest, EmptyHistogram) {
    LatencyHistogram h;
    EXPECT_EQ(h.count(), 0u);
    EXPECT_EQ(h.percentile(99), 0u);
    EXPECT_EQ(h.max(), 0u);
    EXPECT_EQ(h.min(), 0u);
    EXPECT_DOUBLE_EQ(h.mean(), 0.0);
}

TEST(LatencyHistogramTest, SmallValuesAreExact) {
    for (std::uint64_t v = 0; v < 128; ++v) {
        EXPECT_EQ(LatencyHistogram::bucketIndex(v), v);
        EXPECT_EQ(LatencyHistogram::bucketUpperBound(v), v);
    }
}

TEST(LatencyHistogramTest, BucketsAreContiguousAndNarrow) {
    // Walk the bucket edges: the value after a bucket's upper bound must
    // start the next bucket, and each bucket is at most ~1.6% wide.
    for (std::size_t i = 0; i < 2000; ++i) {
        const std::uint64_t upper = LatencyHistogram::bucketUpperBound(i);
        ASSERT_EQ(LatencyHistogram::bucketIndex(upper), i);
        ASSERT_EQ(LatencyHistogram::bucketIndex(upper + 1), i + 1);
        if (i >= 128) {
            const std::uint64_t lower = LatencyHistogram::bucketUpperBound(i - 1) + 1;
            ASSERT_LE(static_cast<double>(upper - lower + 1) / static_cast<double>(lower), 1.0 / 64 + 1e-12);
        }
    }
}

TEST(LatencyHistogramTest, HugeValuesDoNotOverflow) {
    LatencyHistogram h;
    h.record(UINT64_MAX);
    h.record(1);
    EXPECT_EQ(h.max(), UINT64_MAX);
    EXPECT_EQ(h.percentile(100), UINT64_MAX);
    EXPECT_EQ(h.percentile(50), 1u);
}

TEST(LatencyHistogramTest, PercentilesOfUniformData) {
    LatencyHistogram h;
    for (std::uint64_t v = 1; v <= 10000; ++v) h.record(v);
    EXPECT_EQ(h.count(), 10000u);
    EXPECT_EQ(h.min(), 1u);
    EXPECT_EQ(h.max(), 10000u);
    EXPECT_NEAR(h.mean(), 5000.5, 1e-9);
    // Reported values are bucket upper edges: never below the truth, at most 1.6% above.
    EXPECT_GE(h.percentile(50), 5000u);
    EXPECT_LE(h.percentile(50), 5000u * 1.016);
    EXPECT_GE(h.percentile(99), 9900u);
    EXPECT_LE(h.percentile(99), 9900u * 1.016);
    EXPECT_EQ(h.percentile(100), 10000u);
    EXPECT_EQ(h.percentile(0), 1u);
}

TEST(LatencyHistogramTest, P99IgnoresTheSlowestOnePercent) {
    LatencyHistogram h;
    for (int i = 0; i < 990; ++i) h.record(50);
    for (int i = 0; i < 10; ++i) h.record(100000);  // 1% very slow outliers
    EXPECT_EQ(h.percentile(99), 50u);
    EXPECT_GT(h.percentile(99.5), 50u);
    EXPECT_EQ(h.max(), 100000u);
}

TEST(LatencyHistogramTest, MergeAddsCounts) {
    LatencyHistogram a;
    LatencyHistogram b;
    a.record(10);
    a.record(20);
    b.record(1000);
    a.merge(b);
    EXPECT_EQ(a.count(), 3u);
    EXPECT_EQ(a.max(), 1000u);
    EXPECT_EQ(a.min(), 10u);
    a.reset();
    EXPECT_EQ(a.count(), 0u);
}
