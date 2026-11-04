#include <gtest/gtest.h>

#include "ASFWDriver/Scheduling/AsyncWatchdogPolicy.hpp"

using namespace ASFW::Driver;

TEST(AsyncWatchdogPolicyTests, IdlesAtTenMillisecondsOnlyWithoutTransactionsOrStreams) {
    EXPECT_EQ(AsyncWatchdogPeriodUsec(0, false, false), 10'000U);
    EXPECT_EQ(AsyncWatchdogPeriodUsec(1, false, false), 1'000U);
    EXPECT_EQ(AsyncWatchdogPeriodUsec(0, true, false), 1'000U);
    EXPECT_EQ(AsyncWatchdogPeriodUsec(0, false, true), 1'000U);
    EXPECT_EQ(AsyncWatchdogPeriodUsec(4, true, true), 1'000U);
}

TEST(AsyncWatchdogPolicyTests, ReceiveFallbackRemainsTenMillisecondsInWallClockTime) {
    EXPECT_TRUE(AsyncReceiveFallbackDue(1'000'000, 0));
    EXPECT_FALSE(AsyncReceiveFallbackDue(1'009'999, 1'000'000));
    EXPECT_TRUE(AsyncReceiveFallbackDue(1'010'000, 1'000'000));
    EXPECT_FALSE(AsyncReceiveFallbackDue(999'999, 1'000'000));
}

TEST(AsyncWatchdogPolicyTests, IrqProbeRemainsOneHundredMillisecondsInWallClockTime) {
    EXPECT_TRUE(AsyncIrqProbeDue(1'000'000, 0));
    EXPECT_FALSE(AsyncIrqProbeDue(1'099'999, 1'000'000));
    EXPECT_TRUE(AsyncIrqProbeDue(1'100'000, 1'000'000));
    EXPECT_FALSE(AsyncIrqProbeDue(999'999, 1'000'000));
}
