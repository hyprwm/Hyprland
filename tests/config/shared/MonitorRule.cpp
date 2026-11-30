#include <config/shared/monitor/MonitorRule.hpp>

#include <gtest/gtest.h>

using namespace Config;

TEST(MonitorRule, sdrEotfChangeIsASoftMismatch) {
    CMonitorRule rule, other;
    EXPECT_EQ(rule.compare(other), COMPARISON_FULL_MATCH);

    other.m_sdrEotf = NTransferFunction::TF_GAMMA22;
    EXPECT_EQ(rule.compare(other), COMPARISON_SOFT_MISMATCH);
}
