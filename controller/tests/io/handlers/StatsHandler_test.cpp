
#include <string>
#include <vector>

#include "io/handlers/StatsHandler.h"
#include "io/handlers/StatsMessage.h"
#include "mocks/logging/MockLogger.h"
#include <gtest/gtest.h>

TEST(StatsHandler, Create) {

    EXPECT_NO_THROW({ auto statsHandler = creatures::StatsHandler(); });
}

/*
 * There was a bug in the StatsHandler that caused it to fail to parse STATS
 * messages on Linux only. (The bug impacted both macOS and Linux, but it only
 * caused a segfault on Linux.)
 */
TEST(StatsHandler, HandleValid) {

    auto logger = std::make_shared<creatures::NiceMockLogger>();

    auto tokens = std::vector<std::string>();
    tokens.emplace_back("STATS");
    tokens.emplace_back("FREE_HEAP 20394");

    auto statsHandler = creatures::StatsHandler();

    EXPECT_NO_FATAL_FAILURE(statsHandler.handle(logger, tokens));
}

/*
 * The firmware's power-hours odometer appends UP_HRS and MTR_HRS to every
 * STATS message. Both must be recognized (no "unknown token" warning) and
 * their values must reach the parsed StatsMessage.
 */
TEST(StatsHandler, HandlesPowerHours) {

    using ::testing::_;
    using ::testing::HasSubstr;

    auto logger = std::make_shared<creatures::NiceMockLogger>();

    auto tokens = std::vector<std::string>();
    tokens.emplace_back("STATS");
    tokens.emplace_back("HEAP_FREE 20394");
    tokens.emplace_back("TEMP 41.50");
    tokens.emplace_back("UP_HRS 1234");
    tokens.emplace_back("MTR_HRS 56");

    EXPECT_CALL(*logger, logWarning(_, _)).Times(0);
    EXPECT_CALL(*logger, logDebug(_, _)).Times(::testing::AnyNumber());
    EXPECT_CALL(*logger, logDebug(HasSubstr("up_hrs: 1234, mtr_hrs: 56"), _)).Times(1);

    auto statsHandler = creatures::StatsHandler();
    statsHandler.handle(logger, tokens);
}

TEST(StatsHandler, WarnsOnUnknownToken) {

    using ::testing::_;

    auto logger = std::make_shared<creatures::NiceMockLogger>();

    auto tokens = std::vector<std::string>();
    tokens.emplace_back("STATS");
    tokens.emplace_back("NOT_A_STAT 1");

    EXPECT_CALL(*logger, logWarning(_, _)).Times(1);

    auto statsHandler = creatures::StatsHandler();
    statsHandler.handle(logger, tokens);
}
