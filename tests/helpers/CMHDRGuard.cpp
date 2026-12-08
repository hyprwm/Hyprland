#include <helpers/CMType.hpp>

#include <gtest/gtest.h>

using namespace NCMType;

TEST(Helpers, shouldCommitHDRRequires10Bit) {
    // 8-bit link: committing PQ metadata / BT2020-HDR black-screens the panel —
    // the HDR commit must be refused.
    EXPECT_FALSE(shouldCommitHDR(CM_HDR, false));
    EXPECT_FALSE(shouldCommitHDR(CM_HDR_EDID, false));

    // 10-bit link: the HDR preset commits as usual.
    EXPECT_TRUE(shouldCommitHDR(CM_HDR, true));
    EXPECT_TRUE(shouldCommitHDR(CM_HDR_EDID, true));
}

TEST(Helpers, shouldCommitHDRNonHdRPresets) {
    EXPECT_FALSE(shouldCommitHDR(CM_WIDE, true));
    EXPECT_FALSE(shouldCommitHDR(CM_WIDE, false));
    EXPECT_FALSE(shouldCommitHDR(CM_SRGB, true));
    EXPECT_FALSE(shouldCommitHDR(CM_SRGB, false));
    EXPECT_FALSE(shouldCommitHDR(CM_AUTO, true));
    EXPECT_FALSE(shouldCommitHDR(CM_EDID, true));
    EXPECT_FALSE(shouldCommitHDR(CM_DCIP3, true));
    EXPECT_FALSE(shouldCommitHDR(CM_DP3, true));
    EXPECT_FALSE(shouldCommitHDR(CM_ADOBE, true));
}

TEST(Helpers, shouldEnterAutoHDRRequires10Bit) {
    EXPECT_TRUE(shouldEnterAutoHDR(true, true, true));
    EXPECT_FALSE(shouldEnterAutoHDR(true, true, false));
    EXPECT_FALSE(shouldEnterAutoHDR(false, true, true));
    EXPECT_FALSE(shouldEnterAutoHDR(true, false, true));
    EXPECT_FALSE(shouldEnterAutoHDR(false, false, false));
}
