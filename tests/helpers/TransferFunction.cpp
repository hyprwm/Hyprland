#include <helpers/TransferFunction.hpp>

#include <gtest/gtest.h>

using namespace NTransferFunction;

TEST(Helpers, transferFunctionFromStringNamed) {
    EXPECT_EQ(fromString("auto"), TF_AUTO);
    EXPECT_EQ(fromString("srgb"), TF_SRGB);
    EXPECT_EQ(fromString("gamma22"), TF_GAMMA22);
}

TEST(Helpers, transferFunctionFromStringInvalid) {
    EXPECT_EQ(fromString(""), TF_GAMMA22);
    EXPECT_EQ(fromString("invalid"), TF_GAMMA22);
    EXPECT_EQ(fromString("SRGB"), TF_GAMMA22);
    EXPECT_EQ(fromString("default"), TF_GAMMA22);
    EXPECT_EQ(fromString("gamma22force"), TF_GAMMA22);
    EXPECT_EQ(fromString("3"), TF_GAMMA22);
}
