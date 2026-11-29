#include "filter.h"

#include <numeric>
#include <stdexcept>

namespace vsim {

MovingAverageFilter::MovingAverageFilter(std::size_t window) : samples_(window, 0.0) {
    if (window == 0) {
        throw std::invalid_argument("MovingAverageFilter window must be at least 1");
    }
}

double MovingAverageFilter::update(double sample) {
    if (count_ == samples_.size()) {
        sum_ -= samples_[next_];  // the oldest sample leaves the window
    } else {
        ++count_;
    }
    samples_[next_] = sample;
    sum_ += sample;
    next_ = (next_ + 1) % samples_.size();

    if (next_ == 0) {
        // Once per pass, recompute exactly to discard accumulated rounding error.
        sum_ = std::accumulate(samples_.begin(), samples_.begin() + static_cast<std::ptrdiff_t>(count_), 0.0);
    }
    return sum_ / static_cast<double>(count_);
}

void MovingAverageFilter::reset() {
    std::fill(samples_.begin(), samples_.end(), 0.0);
    next_ = 0;
    count_ = 0;
    sum_ = 0.0;
}

}  // namespace vsim
