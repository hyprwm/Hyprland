#include <pointer/cursor/PressHistory.hpp>

#include <algorithm>

#include <gtest/gtest.h>

using namespace Pointer::Cursor;

TEST(CursorPressHistory, NewestPressComesFirst) {
    CPressHistory history;

    history.push({1, 1}, false, false);
    history.push({2, 2}, true, true);
    history.push({3, 3}, false, true);

    EXPECT_EQ(history.positions()[0], Vector2D(3, 3));
    EXPECT_EQ(history.positions()[1], Vector2D(2, 2));
    EXPECT_EQ(history.positions()[2], Vector2D(1, 1));
    EXPECT_EQ(history.killedMask(), 0b010u);
    EXPECT_EQ(history.touchedMask(), 0b011u);
}

TEST(CursorPressHistory, OldestPressFallsOff) {
    CPressHistory history;

    history.push({9, 9}, true, true);
    for (size_t i = 0; i < POINTER_PRESSED_HISTORY_LENGTH; ++i) {
        history.push({0, 0}, false, false);
    }

    EXPECT_EQ(history.killedMask(), 0u);
    EXPECT_EQ(history.touchedMask(), 0u);
    EXPECT_FALSE(std::ranges::contains(history.positions(), Vector2D(9, 9)));
}
