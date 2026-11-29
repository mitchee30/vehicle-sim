#include <gtest/gtest.h>

#include <random>

#include "filter.h"

using namespace vsim;

TEST(MovingAverageTest, ZeroWindowIsRejected) { EXPECT_THROW(MovingAverageFilter(0), std::invalid_argument); }

TEST(MovingAverageTest, ExampleFromTheHeader) {
    MovingAverageFilter filter(3);
    EXPECT_DOUBLE_EQ(filter.update(80), 80.0);              // only one sample so far
    EXPECT_DOUBLE_EQ(filter.update(82), 81.0);              // (80 + 82) / 2
    EXPECT_DOUBLE_EQ(filter.update(78), 80.0);              // (80 + 82 + 78) / 3
    EXPECT_NEAR(filter.update(81), (82 + 78 + 81) / 3.0, 1e-12);  // 80 left the window
    EXPECT_NEAR(filter.update(79), (78 + 81 + 79) / 3.0, 1e-12);
}

TEST(MovingAverageTest, WindowOfOneIsPassThrough) {
    MovingAverageFilter filter(1);
    for (double v : {1.0, -5.0, 1000.0, 0.5}) {
        EXPECT_DOUBLE_EQ(filter.update(v), v);
    }
}

TEST(MovingAverageTest, ConstantInputGivesConstantOutput) {
    MovingAverageFilter filter(5);
    for (int i = 0; i < 100; ++i) {
        EXPECT_DOUBLE_EQ(filter.update(42.0), 42.0);
    }
}

TEST(MovingAverageTest, StepChangeIsReachedAfterOneWindow) {
    MovingAverageFilter filter(4);
    for (int i = 0; i < 4; ++i) filter.update(0.0);
    EXPECT_DOUBLE_EQ(filter.update(100.0), 25.0);
    EXPECT_DOUBLE_EQ(filter.update(100.0), 50.0);
    EXPECT_DOUBLE_EQ(filter.update(100.0), 75.0);
    EXPECT_DOUBLE_EQ(filter.update(100.0), 100.0);  // the old samples are all gone
}

TEST(MovingAverageTest, ReducesNoise) {
    std::mt19937 rng(7);
    std::normal_distribution<double> noise(0.0, 1.0);
    MovingAverageFilter filter(16);
    double rawError = 0;
    double filteredError = 0;
    for (int i = 0; i < 2000; ++i) {
        const double sample = 50.0 + noise(rng);
        const double smoothed = filter.update(sample);
        if (i >= 16) {
            rawError += (sample - 50.0) * (sample - 50.0);
            filteredError += (smoothed - 50.0) * (smoothed - 50.0);
        }
    }
    // Averaging N independent samples divides the variance by N (here 16).
    EXPECT_LT(filteredError, rawError / 8);
}

TEST(MovingAverageTest, StaysAccurateOverMillionsOfSamples) {
    // Huge and tiny values mixed: a running sum that is only ever added to
    // and subtracted from would keep rounding error from the huge ones.
    MovingAverageFilter filter(5);
    for (int i = 0; i < 3'000'001; ++i) filter.update(i % 2 == 0 ? 1e9 : 1e-3);
    double result = 0;
    for (int i = 0; i < 5; ++i) result = filter.update(1.0);
    EXPECT_NEAR(result, 1.0, 1e-9);
}

TEST(MovingAverageTest, ResetForgetsEverything) {
    MovingAverageFilter filter(3);
    filter.update(10);
    filter.update(20);
    filter.reset();
    EXPECT_EQ(filter.count(), 0u);
    EXPECT_DOUBLE_EQ(filter.update(7), 7.0);
    EXPECT_EQ(filter.window(), 3u);
}
