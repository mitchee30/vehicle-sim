#pragma once
#include <array>
#include <cstdint>

namespace vsim {

// Records latencies (in microseconds) and answers "what was the p50 / p99?"
// without keeping every sample.
//
// Keeping every sample and sorting at the end would need gigabytes during a
// 10-minute stress test. Instead each value goes into a bucket. Values below
// 128 us get their own bucket (exact). Larger values keep only their top 7
// significant bits, so every bucket is at most ~1.6% wide - the same idea
// as HdrHistogram, used by most latency-benchmarking tools. Recording is
// O(1) and uses a fixed ~30 KB.
class LatencyHistogram {
public:
    void record(std::uint64_t micros);

    std::uint64_t count() const { return count_; }
    std::uint64_t max() const { return max_; }
    std::uint64_t min() const { return count_ == 0 ? 0 : min_; }
    double mean() const { return count_ == 0 ? 0.0 : static_cast<double>(sum_) / static_cast<double>(count_); }

    // Smallest value V such that at least `percentile`% of samples are <= V
    // (rounded up to the bucket's upper edge, never above max()).
    // percentile in [0, 100]; returns 0 when empty.
    std::uint64_t percentile(double percentile) const;

    void merge(const LatencyHistogram& other);
    void reset();

    // Exposed for tests.
    static std::size_t bucketIndex(std::uint64_t micros);
    static std::uint64_t bucketUpperBound(std::size_t index);

private:
    static constexpr int kSubBucketBits = 7;                          // 128
    static constexpr std::size_t kExact = 1u << kSubBucketBits;      // values 0..127 exact
    static constexpr std::size_t kHalf = kExact / 2;                 // 64 buckets per power of two
    static constexpr std::size_t kBucketCount = kExact + (64 - kSubBucketBits) * kHalf;

    std::array<std::uint64_t, kBucketCount> buckets_{};
    std::uint64_t count_ = 0;
    std::uint64_t sum_ = 0;
    std::uint64_t max_ = 0;
    std::uint64_t min_ = UINT64_MAX;
};

}  // namespace vsim
