#pragma once
#include <cstddef>
#include <vector>

namespace vsim {

// Moving average over the last `window` samples: a simple low-pass filter
// that smooths out sensor noise.
//
// Example with window 3:   input  80  82  78  81  79
//                          output 80  81  80  80.3 79.3
//
// A wider window removes more noise but reacts later to real changes (at
// 10 Hz, a window of 5 delays a step change by about 0.2 s on average).
//
// O(1) per sample: a running sum is kept instead of re-adding the window.
// Adding and subtracting doubles accumulates rounding error over millions of
// samples, so the sum is recomputed exactly once per pass through the window
// (still O(1) amortised).
class MovingAverageFilter {
public:
    explicit MovingAverageFilter(std::size_t window);

    // Adds a sample and returns the average of the last `window` samples (of
    // all samples so far, until `window` have been seen).
    double update(double sample);

    void reset();

    std::size_t window() const { return samples_.size(); }
    std::size_t count() const { return count_; }

private:
    std::vector<double> samples_;  // circular: next_ is where the next sample goes
    std::size_t next_ = 0;
    std::size_t count_ = 0;
    double sum_ = 0.0;
};

}  // namespace vsim
