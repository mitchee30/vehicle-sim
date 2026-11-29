#include <gtest/gtest.h>

#include "options.h"

using namespace vsim;

TEST(OptionsTest, Defaults) {
    const CliParseResult r = parseCli({});
    ASSERT_TRUE(r.error.empty());
    EXPECT_DOUBLE_EQ(r.options.durationSeconds, 0.0);
    EXPECT_EQ(r.options.bus, "ring");
    EXPECT_TRUE(r.options.udp);
    EXPECT_EQ(r.options.udpPort, 9000);
    EXPECT_DOUBLE_EQ(r.options.rateScale, 1.0);
    EXPECT_FALSE(r.options.benchmark);
    EXPECT_EQ(r.options.bufferCapacity, 256u);
}

TEST(OptionsTest, ParsesEveryOption) {
    const CliParseResult r =
        parseCli({"--duration", "2.5", "--bus", "vcan", "--udp-host", "10.0.0.5", "--udp-port", "9100",
                  "--rate-scale", "100", "--log", "out.csv", "--seed", "42", "--buffer", "1024", "-q"});
    ASSERT_TRUE(r.error.empty()) << r.error;
    EXPECT_DOUBLE_EQ(r.options.durationSeconds, 2.5);
    EXPECT_EQ(r.options.bus, "vcan");
    EXPECT_EQ(r.options.udpHost, "10.0.0.5");
    EXPECT_EQ(r.options.udpPort, 9100);
    EXPECT_DOUBLE_EQ(r.options.rateScale, 100.0);
    EXPECT_EQ(r.options.logPath, "out.csv");
    EXPECT_EQ(r.options.seed, 42u);
    EXPECT_EQ(r.options.bufferCapacity, 1024u);
    EXPECT_TRUE(r.options.quiet);
}

TEST(OptionsTest, CanInterfaceImpliesVcan) {
    const CliParseResult r = parseCli({"--can-if", "can0"});
    ASSERT_TRUE(r.error.empty());
    EXPECT_EQ(r.options.bus, "vcan");
    EXPECT_EQ(r.options.canInterface, "can0");
}

TEST(OptionsTest, BenchmarkImpliesQuietNoUdpAndFiveSeconds) {
    const CliParseResult r = parseCli({"--benchmark"});
    ASSERT_TRUE(r.error.empty());
    EXPECT_TRUE(r.options.benchmark);
    EXPECT_TRUE(r.options.quiet);
    EXPECT_FALSE(r.options.udp);
    EXPECT_DOUBLE_EQ(r.options.durationSeconds, 5.0);
    EXPECT_DOUBLE_EQ(parseCli({"--benchmark", "--duration", "1"}).options.durationSeconds, 1.0);
}

TEST(OptionsTest, RejectsBadInput) {
    const std::vector<std::vector<std::string>> bad = {
        {"--bogus"},
        {"--duration"},                // missing value
        {"--duration", "-1"},
        {"--duration", "abc"},
        {"--duration", "nan"},
        {"--bus", "usb"},
        {"--udp-port", "0"},
        {"--udp-port", "70000"},
        {"--udp-port", "-5"},
        {"--rate-scale", "0"},
        {"--rate-scale", "1e9"},
        {"--buffer", "0"},
        {"--seed", "-1"},
        {"--benchmark", "--log", "x.csv"},
    };
    for (const auto& args : bad) {
        EXPECT_FALSE(parseCli(args).error.empty()) << args[0] << (args.size() > 1 ? " " + args[1] : "");
    }
}

TEST(OptionsTest, Help) {
    EXPECT_TRUE(parseCli({"--help"}).options.help);
    EXPECT_TRUE(parseCli({"-h"}).options.help);
    EXPECT_NE(usage("vehicle_sim").find("--benchmark"), std::string::npos);
}
