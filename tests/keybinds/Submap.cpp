#include <keybinds/Manager.hpp>

#include <gtest/gtest.h>

using namespace Keybinds;

TEST(KeybindsSubmap, RejectsUnregisteredSubmap) {
    CKeybindManager manager;

    const auto      RESULT = manager.setSubmap("nonexistent");

    ASSERT_FALSE(RESULT.has_value());
    EXPECT_NE(RESULT.error().find("nonexistent"), std::string::npos);
    EXPECT_TRUE(manager.currentSubmap().empty());
}
