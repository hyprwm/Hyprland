#include <helpers/math/Direction.hpp>

#include <hyprutils/math/Box.hpp>

#include <gtest/gtest.h>

using namespace Math;

TEST(Helpers, directionFromCharValid) {
    EXPECT_EQ(fromChar('r'), DIRECTION_RIGHT);
    EXPECT_EQ(fromChar('l'), DIRECTION_LEFT);
    EXPECT_EQ(fromChar('u'), DIRECTION_UP);
    EXPECT_EQ(fromChar('d'), DIRECTION_DOWN);
    EXPECT_EQ(fromChar('t'), DIRECTION_UP);
    EXPECT_EQ(fromChar('b'), DIRECTION_DOWN);
}

TEST(Helpers, directionFromCharInvalid) {
    EXPECT_EQ(fromChar('x'), DIRECTION_DEFAULT);
    EXPECT_EQ(fromChar('z'), DIRECTION_DEFAULT);
    EXPECT_EQ(fromChar('0'), DIRECTION_DEFAULT);
    EXPECT_EQ(fromChar(' '), DIRECTION_DEFAULT);
    EXPECT_EQ(fromChar('\0'), DIRECTION_DEFAULT);
}

TEST(Helpers, directionToString) {
    EXPECT_STREQ(toString(DIRECTION_UP), "up");
    EXPECT_STREQ(toString(DIRECTION_DOWN), "down");
    EXPECT_STREQ(toString(DIRECTION_LEFT), "left");
    EXPECT_STREQ(toString(DIRECTION_RIGHT), "right");
    EXPECT_STREQ(toString(DIRECTION_DEFAULT), "default");
}

TEST(Helpers, directionFromCharToString) {
    EXPECT_STREQ(toString(fromChar('r')), "right");
    EXPECT_STREQ(toString(fromChar('l')), "left");
    EXPECT_STREQ(toString(fromChar('u')), "up");
    EXPECT_STREQ(toString(fromChar('d')), "down");
    EXPECT_STREQ(toString(fromChar('t')), "up");
    EXPECT_STREQ(toString(fromChar('b')), "down");
    EXPECT_STREQ(toString(fromChar('x')), "default");
}

using Hyprutils::Math::CBox;

static const CBox ORIGIN = {0, 0, 100, 100};

TEST(Helpers, edgesStick) {
    EXPECT_TRUE(edgesStick(0, 0));
    EXPECT_TRUE(edgesStick(0, 1.99));
    EXPECT_TRUE(edgesStick(0, -1.99));
    EXPECT_FALSE(edgesStick(0, 2.0));
    EXPECT_FALSE(edgesStick(0, -2.0));
}

TEST(Helpers, adjacentEdgeLengthAllDirections) {
    EXPECT_EQ(adjacentEdgeLength(ORIGIN, {100, 0, 100, 100}, DIRECTION_RIGHT, false), 100.0);
    EXPECT_EQ(adjacentEdgeLength(ORIGIN, {-100, 0, 100, 100}, DIRECTION_LEFT, false), 100.0);
    EXPECT_EQ(adjacentEdgeLength(ORIGIN, {0, 100, 100, 100}, DIRECTION_DOWN, false), 100.0);
    EXPECT_EQ(adjacentEdgeLength(ORIGIN, {0, -100, 100, 100}, DIRECTION_UP, false), 100.0);

    // wrong side
    EXPECT_FALSE(adjacentEdgeLength(ORIGIN, {100, 0, 100, 100}, DIRECTION_LEFT, false));
    EXPECT_FALSE(adjacentEdgeLength(ORIGIN, {0, 100, 100, 100}, DIRECTION_UP, false));

    EXPECT_FALSE(adjacentEdgeLength(ORIGIN, {100, 0, 100, 100}, DIRECTION_DEFAULT, false));
}

TEST(Helpers, adjacentEdgeLengthGap) {
    EXPECT_EQ(adjacentEdgeLength(ORIGIN, {101.5, 0, 100, 100}, DIRECTION_RIGHT, false), 100.0);
    EXPECT_FALSE(adjacentEdgeLength(ORIGIN, {102, 0, 100, 100}, DIRECTION_RIGHT, false));
    EXPECT_FALSE(adjacentEdgeLength(ORIGIN, {102, 0, 100, 100}, DIRECTION_RIGHT, true));
}

TEST(Helpers, adjacentEdgeLengthPartialEdge) {
    EXPECT_EQ(adjacentEdgeLength(ORIGIN, {100, 50, 100, 100}, DIRECTION_RIGHT, false), 50.0);

    // only touching at a corner
    EXPECT_EQ(adjacentEdgeLength(ORIGIN, {100, 100, 100, 100}, DIRECTION_RIGHT, false), 0.0);
}

TEST(Helpers, adjacentEdgeLengthOverlap) {
    // 40% overlap
    EXPECT_EQ(adjacentEdgeLength(ORIGIN, {60, 0, 100, 100}, DIRECTION_RIGHT, true), 100.0);
    EXPECT_FALSE(adjacentEdgeLength(ORIGIN, {60, 0, 100, 100}, DIRECTION_RIGHT, false));

    // 60% overlap
    EXPECT_FALSE(adjacentEdgeLength(ORIGIN, {40, 0, 100, 100}, DIRECTION_RIGHT, true));

    // containment
    EXPECT_FALSE(adjacentEdgeLength(ORIGIN, {10, 10, 50, 50}, DIRECTION_RIGHT, true));
    EXPECT_FALSE(adjacentEdgeLength({10, 10, 50, 50}, ORIGIN, DIRECTION_LEFT, true));
}
