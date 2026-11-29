#include "latency_histogram.h"

#include <algorithm>
#include <cmath>

namespace vsim {

namespace {

int highestBit(std::uint64_t value) {  // position of the most significant 1 bit
    int bit = 0;
    while (value >>= 1) {
        ++bit;
    }
    return bit;
}

}  // namespace

std::size_t LatencyHistogram::bucketIndex(std::uint64_t micros) {
    if (micros < kExact) {
        return static_cast<std::size_t>(micros);
    }
    // e.g. 1000 us = 0b1111101000: highest bit 9. Keep the top 7 bits
    // (0b1111101 = 125) and throw away the 3 below.
    const int msb = highestBit(micros);
    const int shift = msb - (kSubBucketBits - 1);
    const auto top = static_cast<std::size_t>(micros >> shift);  // in [64, 127]
    return kExact + static_cast<std::size_t>(msb - kSubBucketBits) * kHalf + (top - kHalf);
}

std::uint64_t LatencyHistogram::bucketUpperBound(std::size_t index) {
    if (index < kExact) {
        return index;
    }
    const std::size_t offset = index - kExact;
    const int msb = kSubBucketBits + static_cast<int>(offset / kHalf);
    const std::uint64_t top = kHalf + offset % kHalf;
    const int shift = msb - (kSubBucketBits - 1);
    return ((top + 1) << shift) - 1;  // largest value that maps to this bucket
}

void LatencyHistogram::record(std::uint64_t micros) {
    ++buckets_[bucketIndex(micros)];
    ++count_;
    sum_ += micros;
    max_ = std::max(max_, micros);
    min_ = std::min(min_, micros);
}

std::uint64_t LatencyHistogram::percentile(double percentile) const {
    if (count_ == 0) {
        return 0;
    }
    percentile = std::clamp(percentile, 0.0, 100.0);
    // Rank of the sample we are looking for (1-based): e.g. p99 of 1000 samples is the 990th.
    auto rank = static_cast<std::uint64_t>(std::ceil(percentile / 100.0 * static_cast<double>(count_)));
    rank = std::max<std::uint64_t>(rank, 1);

    std::uint64_t seen = 0;
    for (std::size_t i = 0; i < buckets_.size(); ++i) {
        seen += buckets_[i];
        if (seen >= rank) {
            return std::min(bucketUpperBound(i), max_);
        }
    }
    return max_;
}

void LatencyHistogram::merge(const LatencyHistogram& other) {
    for (std::size_t i = 0; i < buckets_.size(); ++i) {
        buckets_[i] += other.buckets_[i];
    }
    count_ += other.count_;
    sum_ += other.sum_;
    max_ = std::max(max_, other.max_);
    min_ = std::min(min_, other.min_);
}

void LatencyHistogram::reset() { *this = LatencyHistogram(); }

}  // namespace vsim
