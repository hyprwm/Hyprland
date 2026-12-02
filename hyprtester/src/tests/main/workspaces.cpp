#include "tests.hpp"
#include "../../shared.hpp"
#include "../../hyprctlCompat.hpp"
#include <hyprutils/os/Process.hpp>
#include <hyprutils/memory/WeakPtr.hpp>
#include <hyprutils/utils/ScopeGuard.hpp>
#include "../shared.hpp"

#include <chrono>
#include <format>
#include <string>
#include <thread>

using namespace Hyprutils::OS;
using namespace Hyprutils::Memory;
using namespace Hyprutils::Utils;

#define UP CUniquePointer
#define SP CSharedPointer

static bool waitForMonitorListed(const char* name, bool listed) {
    for (int i = 0; i < 50; ++i) {
        if (getFromSocket("/monitors").contains(name) == listed)
            return true;

        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    return false;
}

// All the `SUBTEST`s below are supposed to be independent `TEST_CASE`s.
// But if isolated trivially, some of them fail.
// TODO: investigate and isolate tests by turning `SUBTEST`s into `TEST_CASE`s.

SUBTEST(specialWorkspaceFullscreen) {
    NLog::log("{}Testing special workspace fullscreen detection", Colors::YELLOW);

    CScopeGuard guard = {[&]() {
        NLog::log("{}Cleaning up special workspace fullscreen test", Colors::YELLOW);
        // Close special workspace if open
        auto monitors = getFromSocket("/monitors");
        if (monitors.contains("(special:test_fs_special)") && !monitors.contains("special workspace:  ()"))
            getFromSocket("/dispatch hl.dsp.workspace.toggle_special('test_fs_special')");
        Tests::killAllWindows();
        OK(getFromSocket("/reload"));
    }};

    getFromSocket("/dispatch hl.dsp.focus({ workspace = '1' })");
    ASSERT(Tests::windowCount(), 0);

    NLog::log("{}Test 1: Fullscreen detection on special workspace", Colors::YELLOW);

    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = 'special:test_fs_special' })"));

    SPAWN_KITTY("kitty_special");

    {
        auto str = getFromSocket("/activewindow");
        EXPECT_CONTAINS(str, "class: kitty_special");
        EXPECT_CONTAINS(str, "(special:test_fs_special)");
    }

    OK(getFromSocket("/dispatch hl.dsp.window.fullscreen({ mode = 'fullscreen' })"));

    {
        auto str = getFromSocket("/activewindow");
        EXPECT_CONTAINS(str, "fullscreen: 2");
    }

    {
        auto str = getFromSocket("/monitors");
        EXPECT_CONTAINS(str, "(special:test_fs_special)");
    }

    NLog::log("{}Test 2: Special workspace fullscreen precedence", Colors::YELLOW);

    // Close special workspace before spawning on regular workspace
    OK(getFromSocket("/dispatch hl.dsp.workspace.toggle_special('test_fs_special')"));
    getFromSocket("/dispatch hl.dsp.focus({ workspace = '1' })");

    SPAWN_KITTY("kitty_regular");

    OK(getFromSocket("/dispatch hl.dsp.window.fullscreen({ mode = 'fullscreen' })"));

    {
        auto str = getFromSocket("/activewindow");
        EXPECT_CONTAINS(str, "class: kitty_regular");
        EXPECT_CONTAINS(str, "fullscreen: 2");
    }

    OK(getFromSocket("/dispatch hl.dsp.workspace.toggle_special('test_fs_special')"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:kitty_special' })"));

    {
        auto str = getFromSocket("/activewindow");
        EXPECT_CONTAINS(str, "class: kitty_special");
    }

    NLog::log("{}Test 3: Toggle special workspace hides it", Colors::YELLOW);

    OK(getFromSocket("/dispatch hl.dsp.workspace.toggle_special('test_fs_special')"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:kitty_regular' })"));

    {
        auto str = getFromSocket("/activewindow");
        EXPECT_CONTAINS(str, "class: kitty_regular");
        EXPECT_CONTAINS(str, "fullscreen: 2");
    }

    {
        auto str = getFromSocket("/monitors");
        EXPECT_CONTAINS(str, "special workspace:  ()");
    }
}

SUBTEST(asymmetricGaps) {
    NLog::log("{}Testing asymmetric gap splits", Colors::YELLOW);

    ASSERT(Tests::windowCount(), 0);
    getFromSocket("/dispatch workspace 1");
    getFromSocket("/reload");

    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = 'name:gap_split_test' })"));
    OK(getFromSocket("r/eval hl.config({ general = { gaps_in = 0 } })"));
    OK(getFromSocket("r/eval hl.config({ general = { border_size = 0 } })"));
    OK(getFromSocket("r/eval hl.config({ dwindle = { split_width_multiplier = 1.0 } })"));
    OK(getFromSocket("r/eval hl.workspace_rule({ workspace = 'name:gap_split_test', gaps_out = { top = 0, right = 1000, bottom = 0, left = 0 } })"));

    NLog::log("{}Testing default split (force_split = 0)", Colors::YELLOW);
    OK(getFromSocket("r/eval hl.config({ dwindle = { force_split = 0 } })"));

    SPAWN_KITTY("gaps_kitty_A");
    SPAWN_KITTY("gaps_kitty_B");

    NLog::log("{}Expecting vertical split (B below A)", Colors::YELLOW);
    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:gaps_kitty_A' })"));
    EXPECT_CONTAINS(getFromSocket("/activewindow"), "at: 0,0");
    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:gaps_kitty_B' })"));
    EXPECT_CONTAINS(getFromSocket("/activewindow"), "at: 0,540");

    Tests::killAllWindows();
    ASSERT(Tests::windowCount(), 0);

    NLog::log("{}Testing force_split = 1", Colors::YELLOW);
    OK(getFromSocket("r/eval hl.config({ dwindle = { force_split = 1 } })"));

    SPAWN_KITTY("gaps_kitty_A");
    SPAWN_KITTY("gaps_kitty_B");

    NLog::log("{}Expecting vertical split (B above A)", Colors::YELLOW);
    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:gaps_kitty_B' })"));
    EXPECT_CONTAINS(getFromSocket("/activewindow"), "at: 0,0");
    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:gaps_kitty_A' })"));
    EXPECT_CONTAINS(getFromSocket("/activewindow"), "at: 0,540");

    NLog::log("{}Expecting horizontal split (C left of B)", Colors::YELLOW);
    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:gaps_kitty_B' })"));

    SPAWN_KITTY("gaps_kitty_C");

    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:gaps_kitty_C' })"));
    EXPECT_CONTAINS(getFromSocket("/activewindow"), "at: 0,0");
    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:gaps_kitty_B' })"));
    EXPECT_CONTAINS(getFromSocket("/activewindow"), "at: 460,0");

    Tests::killAllWindows();
    ASSERT(Tests::windowCount(), 0);

    NLog::log("{}Testing force_split = 2", Colors::YELLOW);
    OK(getFromSocket("r/eval hl.config({ dwindle = { force_split = 2 } })"));

    SPAWN_KITTY("gaps_kitty_A");
    SPAWN_KITTY("gaps_kitty_B");

    NLog::log("{}Expecting vertical split (B below A)", Colors::YELLOW);
    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:gaps_kitty_A' })"));
    EXPECT_CONTAINS(getFromSocket("/activewindow"), "at: 0,0");
    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:gaps_kitty_B' })"));
    EXPECT_CONTAINS(getFromSocket("/activewindow"), "at: 0,540");

    NLog::log("{}Expecting horizontal split (C right of A)", Colors::YELLOW);
    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:gaps_kitty_A' })"));

    SPAWN_KITTY("gaps_kitty_C");

    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:gaps_kitty_A' })"));
    EXPECT_CONTAINS(getFromSocket("/activewindow"), "at: 0,0");
    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:gaps_kitty_C' })"));
    EXPECT_CONTAINS(getFromSocket("/activewindow"), "at: 460,0");

    // kill all
    NLog::log("{}Killing all windows", Colors::YELLOW);
    Tests::killAllWindows();
}

SUBTEST(workspaceHistoryMultiMon) {
    NLog::log("{}Testing multimon workspace history tracker", Colors::YELLOW);

    // Initial state:
    OK(getFromSocket("/dispatch hl.dsp.focus({ monitor = 'HEADLESS-2' })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '10' })"));
    SPAWN_KITTY("a");
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '11' })"));
    SPAWN_KITTY("a");

    OK(getFromSocket("/dispatch hl.dsp.focus({ monitor = 'HEADLESS-3' })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '12' })"));
    SPAWN_KITTY("a");

    OK(getFromSocket("/dispatch hl.dsp.focus({ monitor = 'HEADLESS-2' })"));
    {
        auto str = getFromSocket("/activeworkspace");
        EXPECT_CONTAINS(str, "workspace 11");
    }
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = 'previous_per_monitor' })"));
    {
        auto str = getFromSocket("/activeworkspace");
        EXPECT_CONTAINS(str, "workspace 10");
    }

    NLog::log("{}Killing all windows", Colors::YELLOW);
    Tests::killAllWindows();
}

SUBTEST(multimonBAF) {
    NLog::log("{}Testing multimon back and forth", Colors::YELLOW);

    OK(getFromSocket("/eval hl.config({ binds = { workspace_back_and_forth = 1 } })"));

    OK(getFromSocket("/dispatch hl.dsp.focus({ monitor = 'HEADLESS-2' })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '1' })"));

    SPAWN_KITTY("a");

    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '2' })"));

    SPAWN_KITTY("a");

    OK(getFromSocket("/dispatch hl.dsp.focus({ monitor = 'HEADLESS-3' })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '3' })"));

    SPAWN_KITTY("a");

    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '3' })"));

    {
        auto str = getFromSocket("/activeworkspace");
        EXPECT_CONTAINS(str, "workspace 2 ");
    }

    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '4' })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '4' })"));

    {
        auto str = getFromSocket("/activeworkspace");
        EXPECT_CONTAINS(str, "workspace 2 ");
    }

    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '2' })"));

    {
        auto str = getFromSocket("/activeworkspace");
        EXPECT_CONTAINS(str, "workspace 4 ");
    }

    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '3' })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '3' })"));

    {
        auto str = getFromSocket("/activeworkspace");
        EXPECT_CONTAINS(str, "workspace 4 ");
    }

    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '2' })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '3' })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '1' })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '1' })"));

    {
        auto str = getFromSocket("/activeworkspace");
        EXPECT_CONTAINS(str, "workspace 3 ");
    }

    OK(getFromSocket("/dispatch hl.dsp.focus({ monitor = 'HEADLESS-2' })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '1', on_current_monitor = true })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ monitor = 'HEADLESS-3' })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '3', on_current_monitor = true })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '4', on_current_monitor = true })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '2', on_current_monitor = true })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '2', on_current_monitor = true })"));

    {
        auto str = getFromSocket("/activeworkspace");
        EXPECT_CONTAINS(str, "workspace 4 ");
        EXPECT_CONTAINS(str, "on monitor HEADLESS-3:");
    }

    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '1' })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '1' })"));

    {
        auto str = getFromSocket("/activeworkspace");
        EXPECT_CONTAINS(str, "workspace 4 ");
        EXPECT_CONTAINS(str, "on monitor HEADLESS-3:");
    }

    OK(getFromSocket("/eval hl.config({ binds = { workspace_back_and_forth = 2 } })"));

    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '1' })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '1' })"));

    // There should be no previous on monitor HEADLESS-2
    {
        auto str = getFromSocket("/activeworkspace");
        EXPECT_CONTAINS(str, "workspace 1 ");
        EXPECT_CONTAINS(str, "on monitor HEADLESS-2:");
    }

    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '3', on_current_monitor = true })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '3', on_current_monitor = true })"));

    {
        auto str = getFromSocket("/activeworkspace");
        EXPECT_CONTAINS(str, "workspace 1 ");
        EXPECT_CONTAINS(str, "on monitor HEADLESS-2:");
    }

    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '1' })"));

    {
        auto str = getFromSocket("/activeworkspace");
        EXPECT_CONTAINS(str, "workspace 3 ");
        EXPECT_CONTAINS(str, "on monitor HEADLESS-2:");
    }

    Tests::killAllWindows();
}

SUBTEST(multimonFocus) {
    NLog::log("{}Testing multimon focus and move", Colors::YELLOW);

    OK(getFromSocket("/eval hl.config({ input = { follow_mouse = 0 } })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ monitor = 'HEADLESS-3' })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '8' })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ monitor = 'HEADLESS-2' })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '7' })"));

    for (auto const& win : {"a", "b"}) {
        SPAWN_KITTY(win);
    }

    // Test that focus of a workspace with no windows works.
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = 8 })"));
    auto str = getFromSocket("/activeworkspace");
    ASSERT_CONTAINS(str, "workspace 8 (");
    ASSERT_CONTAINS(str, ") on monitor HEADLESS-3:\n");

    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:a' })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ direction = 'right' })"));

    {
        auto str = getFromSocket("/activeworkspace");
        EXPECT_CONTAINS(str, "workspace 7 ");
    }

    {
        auto str = getFromSocket("/activewindow");
        EXPECT_CONTAINS(str, "class: b");
    }

    OK(getFromSocket("/dispatch hl.dsp.focus({ direction = 'right' })"));

    {
        auto str = getFromSocket("/activeworkspace");
        EXPECT_CONTAINS(str, "workspace 8 ");
    }

    SPAWN_KITTY("c");

    {
        auto str = getFromSocket("/activewindow");
        EXPECT_CONTAINS(str, "class: c");
    }

    {
        auto str = getFromSocket("/activeworkspace");
        EXPECT_CONTAINS(str, "workspace 8 ");
    }

    OK(getFromSocket("/dispatch hl.dsp.focus({ direction = 'left' })"));

    {
        auto str = getFromSocket("/activewindow");
        EXPECT_CONTAINS(str, "class: b");
    }

    {
        auto str = getFromSocket("/activeworkspace");
        EXPECT_CONTAINS(str, "workspace 7 ");
    }

    OK(getFromSocket("/dispatch hl.dsp.window.move({ direction = 'right' })"));

    {
        auto str = getFromSocket("/activewindow");
        ASSERT_CONTAINS(str, "class: b");
    }

    {
        auto str = getFromSocket("/activeworkspace");
        ASSERT_CONTAINS(str, "workspace 8 ");
    }

    OK(getFromSocket("/dispatch hl.dsp.focus({ direction = 'right' })"));

    {
        auto str = getFromSocket("/activewindow");
        ASSERT_CONTAINS(str, "class: c");
    }

    {
        auto str = getFromSocket("/activeworkspace");
        ASSERT_CONTAINS(str, "workspace 8 ");
    }

    OK(getFromSocket("/dispatch hl.dsp.focus({ direction = 'left' })"));

    OK(getFromSocket("/eval hl.config({ general = { no_focus_fallback = true } })"));
    OK(getFromSocket("/eval hl.config({ binds = { window_direction_monitor_fallback = false } })"));

    ASSERT_NOT(getFromSocket("/dispatch hl.dsp.focus({ direction = 'left' })"), "ok");

    {
        auto str = getFromSocket("/activewindow");
        ASSERT_CONTAINS(str, "class: b");
    }

    {
        auto str = getFromSocket("/activeworkspace");
        ASSERT_CONTAINS(str, "workspace 8 ");
    }

    OK(getFromSocket("/dispatch hl.dsp.window.move({ direction = 'left' })"));

    {
        auto str = getFromSocket("/activewindow");
        ASSERT_CONTAINS(str, "class: b");
    }

    {
        auto str = getFromSocket("/activeworkspace");
        ASSERT_CONTAINS(str, "workspace 8 ");
    }

    OK(getFromSocket("/reload"));

    Tests::killAllWindows();
}

SUBTEST(dynamicWsEffects) {
    // test dynamic workspace effects, they shouldn't lag

    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '69' })"));

    SPAWN_KITTY("bitch");

    OK(getFromSocket("r/eval hl.config({ decoration = { rounding = { top_left = 5, top_right = 10, bottom_right = 15, bottom_left = 20 } } })"));
    ASSERT(getFromSocket("/getprop class:bitch rounding"), "5 10 15 20");

    OK(getFromSocket("r/eval hl.workspace_rule({ workspace = '69', border_size = 20 })"));
    OK(getFromSocket("r/eval hl.workspace_rule({ workspace = '69', no_rounding = true })"));

    ASSERT(getFromSocket("/getprop class:bitch border_size"), "20");
    ASSERT(getFromSocket("/getprop class:bitch rounding"), "0");

    OK(getFromSocket("r/eval hl.workspace_rule({ workspace = '69', no_rounding = false })"));
    ASSERT(getFromSocket("/getprop class:bitch rounding"), "5 10 15 20");

    OK(getFromSocket("/reload"));

    Tests::killAllWindows();
}

TEST_CASE(workspaceRelativeNegativeClamp) {
    bool        monitorCreated = false;
    CScopeGuard guard          = {[this, &monitorCreated]() {
        EXPECT(Tests::killAllWindows(), true);
        if (monitorCreated) {
            EXPECT_OK(getFromSocket("/output remove HEADLESS-3"));
            EXPECT(waitForMonitorListed("HEADLESS-3", false), true);
        }
        EXPECT_OK(getFromSocket("/reload"));
        EXPECT_OK(getFromSocket("/dispatch hl.dsp.focus({ monitor = 'HEADLESS-2' })"));
        EXPECT_OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '1' })"));
    }};

    OK(getFromSocket("/eval hl.config({ binds = { workspace_back_and_forth = 0 }, input = { follow_mouse = 0 } })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ monitor = 'HEADLESS-2' })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '1', on_current_monitor = true })"));
    ASSERT_CONTAINS(getFromSocket("/activeworkspace"), "workspace 1 (1) on monitor HEADLESS-2:");
    SPAWN_KITTY("workspace_relative_negative_clamp");

    ASSERT_NOT_CONTAINS(getFromSocket("/monitors all"), "HEADLESS-3");
    OK(getFromSocket("/output create headless HEADLESS-3"));
    monitorCreated = true;
    ASSERT(waitForMonitorListed("HEADLESS-3", true), true);
    OK(getFromSocket("/dispatch hl.dsp.focus({ monitor = 'HEADLESS-3' })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '2', on_current_monitor = true })"));
    ASSERT_CONTAINS(getFromSocket("/activeworkspace"), "workspace 2 (2) on monitor HEADLESS-3:");

    // Regresses #16748: underflow must not focus workspace 1 on the other monitor.
    for (const auto& selector : {"r-1", "r-100"}) {
        OK(getFromSocket(std::format("/dispatch hl.dsp.focus({{ workspace = '{}' }})", selector)));
        ASSERT_CONTAINS(getFromSocket("/activeworkspace"), "workspace 2 (2) on monitor HEADLESS-3:");
        ASSERT_CONTAINS(getFromSocket("/workspaces"), "workspace 1 (1) on monitor HEADLESS-2:");
    }

    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = 'r+1' })"));
    ASSERT_CONTAINS(getFromSocket("/activeworkspace"), "workspace 3 (3) on monitor HEADLESS-3:");
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = 'r-1' })"));
    ASSERT_CONTAINS(getFromSocket("/activeworkspace"), "workspace 2 (2) on monitor HEADLESS-3:");

    // Clamp to the first available workspace, not simply the current workspace.
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '4' })"));
    ASSERT_CONTAINS(getFromSocket("/activeworkspace"), "workspace 4 (4) on monitor HEADLESS-3:");
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = 'r-100' })"));
    ASSERT_CONTAINS(getFromSocket("/activeworkspace"), "workspace 2 (2) on monitor HEADLESS-3:");
    ASSERT_CONTAINS(getFromSocket("/workspaces"), "workspace 1 (1) on monitor HEADLESS-2:");
}

TEST_CASE(workspaceRelativeNegativeClampRules) {
    bool        monitorCreated = false;
    CScopeGuard guard          = {[this, &monitorCreated]() {
        if (monitorCreated) {
            EXPECT_OK(getFromSocket("/output remove HEADLESS-3"));
            EXPECT(waitForMonitorListed("HEADLESS-3", false), true);
        }
        EXPECT_OK(getFromSocket("/reload"));
        EXPECT_OK(getFromSocket("/dispatch hl.dsp.focus({ monitor = 'HEADLESS-2' })"));
        EXPECT_OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '1' })"));
    }};

    OK(getFromSocket("/eval hl.config({ binds = { workspace_back_and_forth = 0 }, input = { follow_mouse = 0 } })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ monitor = 'HEADLESS-2' })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '10', on_current_monitor = true })"));
    ASSERT_CONTAINS(getFromSocket("/activeworkspace"), "workspace 10 (10) on monitor HEADLESS-2:");

    ASSERT_NOT_CONTAINS(getFromSocket("/monitors all"), "HEADLESS-3");
    OK(getFromSocket("/output create headless HEADLESS-3"));
    monitorCreated = true;
    ASSERT(waitForMonitorListed("HEADLESS-3", true), true);
    OK(getFromSocket("/dispatch hl.dsp.focus({ monitor = 'HEADLESS-3' })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '4', on_current_monitor = true })"));
    ASSERT_CONTAINS(getFromSocket("/activeworkspace"), "workspace 4 (4) on monitor HEADLESS-3:");

    OK(getFromSocket("/eval hl.workspace_rule({ workspace = '1', monitor = 'HEADLESS-2', persistent = false })"));
    OK(getFromSocket("/eval hl.workspace_rule({ workspace = '2', monitor = 'HEADLESS-2', persistent = false })"));
    Tests::sync();

    // Only rules exclude 1 and 2; the first available workspace must be created.
    const auto INITIAL_WORKSPACES = getFromSocket("/workspaces");
    ASSERT_NOT_CONTAINS(INITIAL_WORKSPACES, "workspace 1 (1)");
    ASSERT_NOT_CONTAINS(INITIAL_WORKSPACES, "workspace 2 (2)");
    ASSERT_NOT_CONTAINS(INITIAL_WORKSPACES, "workspace 3 (3)");

    for (const auto& selector : {"r-100", "r-1"}) {
        OK(getFromSocket(std::format("/dispatch hl.dsp.focus({{ workspace = '{}' }})", selector)));
        ASSERT_CONTAINS(getFromSocket("/activeworkspace"), "workspace 3 (3) on monitor HEADLESS-3:");

        const auto WORKSPACES = getFromSocket("/workspaces");
        ASSERT_NOT_CONTAINS(WORKSPACES, "workspace 1 (1)");
        ASSERT_NOT_CONTAINS(WORKSPACES, "workspace 2 (2)");
        ASSERT_CONTAINS(WORKSPACES, "workspace 10 (10) on monitor HEADLESS-2:");
    }
}

// TODO: decompose this into multiple test cases
TEST_CASE(workspacesCombined) {
    NLog::log("{}Checking persistent no-mon", Colors::YELLOW);
    OK(getFromSocket("r/eval hl.workspace_rule({ workspace = '966', persistent = true })"));

    {
        auto str = getFromSocket("/workspaces");
        ASSERT_CONTAINS(str, "workspace 966 (966)");
    }

    OK(getFromSocket("/reload"));

    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '1' })"));

    NLog::log("{}Spawning kittyProc on ws 1", Colors::YELLOW);
    SPAWN_KITTY("a");

    NLog::log("{}Switching to workspace 3", Colors::YELLOW);
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '3' })"));

    NLog::log("{}Spawning kittyProc on ws 3", Colors::YELLOW);
    SPAWN_KITTY("b");

    NLog::log("{}Switching to workspace 1", Colors::YELLOW);
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '1' })"));

    NLog::log("{}Switching to workspace +1", Colors::YELLOW);
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '+1' })"));

    {
        auto str = getFromSocket("/activeworkspace");
        ASSERT_STARTS_WITH(str, "workspace 2 (2)");
    }

    // check if the other workspaces are alive
    {
        auto str = getFromSocket("/workspaces");
        ASSERT_CONTAINS(str, "workspace 3 (3)");
        ASSERT_CONTAINS(str, "workspace 1 (1)");
    }

    NLog::log("{}Switching to workspace 1", Colors::YELLOW);
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '1' })"));

    {
        auto str = getFromSocket("/workspaces");
        ASSERT_NOT_CONTAINS(str, "workspace 2 (2)");
    }

    NLog::log("{}Switching to workspace m+1", Colors::YELLOW);
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = 'm+1' })"));

    {
        auto str = getFromSocket("/activeworkspace");
        ASSERT_STARTS_WITH(str, "workspace 3 (3)");
    }

    NLog::log("{}Switching to workspace -1", Colors::YELLOW);
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '-1' })"));

    {
        auto str = getFromSocket("/activeworkspace");
        ASSERT_STARTS_WITH(str, "workspace 2 (2)");
    }

    NLog::log("{}Switching to workspace 1", Colors::YELLOW);
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '1' })"));

    NLog::log("{}Switching to workspace r+1", Colors::YELLOW);
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = 'r+1' })"));

    {
        auto str = getFromSocket("/activeworkspace");
        ASSERT_STARTS_WITH(str, "workspace 2 (2)");
    }

    NLog::log("{}Switching to workspace r+1", Colors::YELLOW);
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = 'r+1' })"));

    {
        auto str = getFromSocket("/activeworkspace");
        ASSERT_STARTS_WITH(str, "workspace 3 (3)");
    }

    NLog::log("{}Switching to workspace r~1", Colors::YELLOW);
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = 'r~1' })"));

    {
        auto str = getFromSocket("/activeworkspace");
        ASSERT_STARTS_WITH(str, "workspace 1 (1)");
    }

    NLog::log("{}Switching to workspace empty", Colors::YELLOW);
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = 'empty' })"));

    {
        auto str = getFromSocket("/activeworkspace");
        ASSERT_STARTS_WITH(str, "workspace 2 (2)");
    }

    NLog::log("{}Switching to workspace previous", Colors::YELLOW);
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = 'previous' })"));

    {
        auto str = getFromSocket("/activeworkspace");
        ASSERT_STARTS_WITH(str, "workspace 1 (1)");
    }

    NLog::log("{}Switching to workspace name:TEST_WORKSPACE_NULL", Colors::YELLOW);
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = 'name:TEST_WORKSPACE_NULL' })"));

    {
        auto str = getFromSocket("/activeworkspace");
        ASSERT_STARTS_WITH(str, "workspace TEST_WORKSPACE_NULL (TEST_WORKSPACE_NULL)");
    }

    NLog::log("{}Switching to workspace 1", Colors::YELLOW);
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '1' })"));

    // add a new monitor
    NLog::log("{}Adding a new monitor", Colors::YELLOW);
    ASSERT(getFromSocket("/output create headless HEADLESS-3"), "ok");

    // should take workspace 2
    {
        auto str = getFromSocket("/monitors");
        ASSERT_CONTAINS(str, "active workspace: 2 (2)");
        ASSERT_CONTAINS(str, "active workspace: 1 (1)");
        ASSERT_CONTAINS(str, "HEADLESS-3");
    }

    // focus the first monitor
    OK(getFromSocket("/dispatch hl.dsp.focus({ monitor = 'HEADLESS-2' })"));

    {
        auto str = getFromSocket("/activeworkspace");
        ASSERT_STARTS_WITH(str, "workspace 1 (1)");
    }

    NLog::log("{}Switching to workspace r+1", Colors::YELLOW);
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = 'r+1' })"));

    {
        auto str = getFromSocket("/activeworkspace");
        ASSERT_STARTS_WITH(str, "workspace 3 (3)");
    }

    NLog::log("{}Switching to workspace r~2", Colors::YELLOW);
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '1' })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = 'r~2' })"));

    {
        auto str = getFromSocket("/activeworkspace");
        ASSERT_STARTS_WITH(str, "workspace 3 (3)");
    }

    NLog::log("{}Switching to workspace m+1", Colors::YELLOW);
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = 'm+1' })"));

    {
        auto str = getFromSocket("/activeworkspace");
        ASSERT_STARTS_WITH(str, "workspace 1 (1)");
    }

    NLog::log("{}Switching to workspace 1", Colors::YELLOW);
    // no OK: this will throw an error as it should
    getFromSocket("/dispatch hl.dsp.focus({ workspace = '1' })");

    {
        auto str = getFromSocket("/activeworkspace");
        ASSERT_STARTS_WITH(str, "workspace 1 (1)");
    }

    NLog::log("{}Testing back_and_forth", Colors::YELLOW);
    OK(getFromSocket("/eval hl.config({ binds = { workspace_back_and_forth = true } })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '1' })"));

    {
        auto str = getFromSocket("/activeworkspace");
        ASSERT_STARTS_WITH(str, "workspace 3 (3)");
    }

    OK(getFromSocket("/eval hl.config({ binds = { workspace_back_and_forth = false } })"));

    NLog::log("{}Testing hide_special_on_workspace_change", Colors::YELLOW);
    OK(getFromSocket("/eval hl.config({ binds = { hide_special_on_workspace_change = true } })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = 'special:HELLO' })"));

    {
        auto str = getFromSocket("/monitors");
        ASSERT_CONTAINS(str, "special workspace: special:HELLO (special:HELLO)");
    }

    // no OK: will err (it shouldn't prolly but oh well)
    getFromSocket("/dispatch hl.dsp.focus({ workspace = '3' })");

    {
        auto str = getFromSocket("/monitors");
        ASSERT_COUNT_STRING(str, "special workspace:  ()", 2);
    }

    OK(getFromSocket("/eval hl.config({ binds = { hide_special_on_workspace_change = false } })"));

    NLog::log("{}Testing allow_workspace_cycles", Colors::YELLOW);
    OK(getFromSocket("/eval hl.config({ binds = { allow_workspace_cycles = true } })"));

    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '1' })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '3' })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '1' })"));

    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = 'previous' })"));

    {
        auto str = getFromSocket("/activeworkspace");
        ASSERT_STARTS_WITH(str, "workspace 3 (3)");
    }

    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = 'previous' })"));

    {
        auto str = getFromSocket("/activeworkspace");
        ASSERT_STARTS_WITH(str, "workspace 1 (1)");
    }

    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = 'previous' })"));

    {
        auto str = getFromSocket("/activeworkspace");
        ASSERT_STARTS_WITH(str, "workspace 3 (3)");
    }

    OK(getFromSocket("/eval hl.config({ binds = { allow_workspace_cycles = false } })"));

    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '1' })"));

    NLog::log("{}Killing all windows", Colors::YELLOW);
    Tests::killAllWindows();

    // spawn 3 kitties
    NLog::log("{}Testing focus_preferred_method", Colors::YELLOW);
    OK(getFromSocket("/eval hl.config({ dwindle = { force_split = 2 } })"));
    SPAWN_KITTY("kitty_A");
    SPAWN_KITTY("kitty_B");
    SPAWN_KITTY("kitty_C");
    OK(getFromSocket("/eval hl.config({ dwindle = { force_split = 0 } })"));

    // focus kitty 2: will be top right (dwindle)
    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:kitty_B' })"));

    // resize it to be a bit taller
    OK(getFromSocket("/dispatch hl.dsp.window.resize({ x = 20, y = 20, relative = true })"));

    // now we test focus methods.
    OK(getFromSocket("/eval hl.config({ binds = { focus_preferred_method = 0 } })"));

    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:kitty_C' })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:kitty_A' })"));

    OK(getFromSocket("/dispatch hl.dsp.focus({ direction = 'right' })"));

    {
        auto str = getFromSocket("/activewindow");
        ASSERT_CONTAINS(str, "class: kitty_C");
    }

    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:kitty_A' })"));

    OK(getFromSocket("/eval hl.config({ binds = { focus_preferred_method = 1 } })"));

    OK(getFromSocket("/dispatch hl.dsp.focus({ direction = 'right' })"));

    {
        auto str = getFromSocket("/activewindow");
        ASSERT_CONTAINS(str, "class: kitty_B");
    }

    NLog::log("{}Testing movefocus_cycles_fullscreen", Colors::YELLOW);
    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:kitty_A' })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ monitor = 'HEADLESS-3' })"));
    SPAWN_KITTY("kitty_D");
    {
        auto str = getFromSocket("/activewindow");
        ASSERT_CONTAINS(str, "class: kitty_D");
    }

    OK(getFromSocket("/dispatch hl.dsp.focus({ monitor = 'l' })"));

    {
        auto str = getFromSocket("/activewindow");
        ASSERT_CONTAINS(str, "class: kitty_A");
    }

    OK(getFromSocket("/eval hl.config({ binds = { movefocus_cycles_fullscreen = false } })"));
    OK(getFromSocket("/dispatch hl.dsp.window.fullscreen({ mode = 'fullscreen' })"));

    OK(getFromSocket("/dispatch hl.dsp.focus({ direction = 'right' })"));

    {
        auto str = getFromSocket("/activewindow");
        ASSERT_CONTAINS(str, "class: kitty_D");
    }

    OK(getFromSocket("/dispatch hl.dsp.focus({ monitor = 'l' })"));

    {
        auto str = getFromSocket("/activewindow");
        ASSERT_CONTAINS(str, "class: kitty_A");
    }

    OK(getFromSocket("/eval hl.config({ binds = { movefocus_cycles_fullscreen = true } })"));

    OK(getFromSocket("/dispatch hl.dsp.focus({ direction = 'right' })"));

    {
        auto str = getFromSocket("/activewindow");
        ASSERT_CONTAINS(str, "class: kitty_B");
    }

    // kill all
    NLog::log("{}Killing all windows", Colors::YELLOW);
    Tests::killAllWindows();

    CALL_SUBTEST(multimonBAF);
    // Test with both `no_warps=true` and `no_warps=false`
    for (std::string conf : {"cursor={no_warps=true}", "cursor={no_warps=false}"}) {
        NLog::yellow("Setting hl.config({{{}}})", conf);
        OK(getFromSocket("/eval hl.config({" + conf + "})"));
        CALL_SUBTEST(multimonFocus);
    }
    CALL_SUBTEST(workspaceHistoryMultiMon);

    // destroy the headless output
    OK(getFromSocket("/output remove HEADLESS-3"));

    CALL_SUBTEST(specialWorkspaceFullscreen);
    CALL_SUBTEST(asymmetricGaps);
    CALL_SUBTEST(dynamicWsEffects);

    NLog::log("{}Expecting 0 windows", Colors::YELLOW);
    ASSERT(Tests::windowCount(), 0);
}

TEST_CASE(workspacesFollowProperNoGaps) {
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = \"100\" })"));
    OK(getFromSocket(R"#(/eval hl.workspace_rule({ workspace = "w[tv1]", gaps_out = 0, gaps_in = 0 })
 hl.workspace_rule({ workspace = "f[1]",   gaps_out = 0, gaps_in = 0 })
 hl.window_rule({
     name  = "no-gaps-wtv1",
     match = { float = false, workspace = "w[tv1]" },
     border_size = 0,
     rounding    = 0,
 })
 hl.window_rule({
     name  = "no-gaps-f1",
     match = { float = false, workspace = "f[1]" },
     border_size = 0,
     rounding    = 0,
 })
    )#"));

    SPAWN_KITTY("a");

    {
        auto str = getFromSocket("/activewindow");
        ASSERT_CONTAINS(str, "size: 1920,1080");
    }

    SPAWN_KITTY("a");

    OK(getFromSocket("/dispatch hl.dsp.window.move({ workspace = \"101\" })"));

    {
        auto str = getFromSocket("/activewindow");
        ASSERT_CONTAINS(str, "size: 1920,1080");
    }

    {
        auto str = getFromSocket("/activeworkspace");
        ASSERT_CONTAINS(str, "workspace 101 (101)");
    }
}

TEST_CASE(workspacesSmartGapsDirectionalMoveAcrossMonitors) {
    static constexpr const char* LEFT_OUTPUT  = "HSG-L";
    static constexpr const char* RIGHT_OUTPUT = "HSG-R";

    CScopeGuard                  guard = {[&]() {
        Tests::killAllWindows();
        getFromSocket(std::string("/output remove ") + RIGHT_OUTPUT);
        getFromSocket(std::string("/output remove ") + LEFT_OUTPUT);
        OK(getFromSocket("/reload"));
    }};

    getFromSocket(std::string("/output remove ") + RIGHT_OUTPUT);
    ASSERT(waitForMonitorListed(RIGHT_OUTPUT, false), true);
    getFromSocket(std::string("/output remove ") + LEFT_OUTPUT);
    ASSERT(waitForMonitorListed(LEFT_OUTPUT, false), true);

    OK(getFromSocket(R"#(/eval hl.monitor({ output = "HSG-L", mode = "1920x1080@60", position = "20000x0", scale = "1" })
hl.monitor({ output = "HSG-R", mode = "1920x1080@60", position = "21920x0", scale = "1" })
    )#"));

    OK(getFromSocket(std::string("/output create headless ") + LEFT_OUTPUT));
    ASSERT(waitForMonitorListed(LEFT_OUTPUT, true), true);
    OK(getFromSocket(std::string("/output create headless ") + RIGHT_OUTPUT));
    ASSERT(waitForMonitorListed(RIGHT_OUTPUT, true), true);

    OK(getFromSocket(R"#(/eval hl.config({
    general = { layout = "dwindle", gaps_out = 20, gaps_in = 5, border_size = 2 },
    binds = { window_direction_monitor_fallback = true },
})
hl.workspace_rule({ workspace = "w[tv1]", gaps_out = 0, gaps_in = 0 })
hl.window_rule({
    name = "smart-gaps-single-tiled-no-border",
    match = { float = false, workspace = "w[tv1]" },
    border_size = 0,
    rounding = 0,
})
    )#"));

    OK(getFromSocket("/dispatch hl.dsp.focus({ monitor = 'HSG-L' })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '230' })"));
    SPAWN_KITTY("smart_gaps_src_a");
    SPAWN_KITTY("smart_gaps_src_b");

    {
        auto str = getFromSocket("/activewindow");
        ASSERT_CONTAINS(str, "class: smart_gaps_src_b");
        ASSERT_CONTAINS(str, "size: 931,1036");
    }

    OK(getFromSocket("/dispatch hl.dsp.focus({ monitor = 'HSG-R' })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '231' })"));
    SPAWN_KITTY("smart_gaps_dst");

    {
        auto str = getFromSocket("/activewindow");
        ASSERT_CONTAINS(str, "class: smart_gaps_dst");
        ASSERT_CONTAINS(str, "size: 1920,1080");
    }

    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:smart_gaps_src_b' })"));
    OK(getFromSocket("/dispatch hl.dsp.window.move({ direction = 'right' })"));

    {
        auto str = getFromSocket("/activewindow");
        ASSERT_CONTAINS(str, "class: smart_gaps_src_b");
        ASSERT_CONTAINS(str, "size: 931,1036");
    }

    OK(getFromSocket("/dispatch hl.dsp.focus({ monitor = 'HSG-L' })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:smart_gaps_src_a' })"));

    {
        auto str = getFromSocket("/activewindow");
        ASSERT_CONTAINS(str, "class: smart_gaps_src_a");
        ASSERT_CONTAINS(str, "size: 1920,1080");
    }
}

TEST_CASE(workspaceRenameChangeID) {
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = \"150\" })"));
    SPAWN_KITTY("a");

    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = \"name:coce\" })"));
    SPAWN_KITTY("a");

    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = \"100\" })"));

    {
        auto str = getFromSocket("/activeworkspace");
        ASSERT_CONTAINS(str, "workspace 100 (100)");
    }

    OK(getFromSocket("/dispatch hl.dsp.workspace.change_id({ workspace = \"100\", id = 101 })"));

    {
        auto str = getFromSocket("/activeworkspace");
        ASSERT_CONTAINS(str, "workspace 101 (101)");
    }

    NOK(getFromSocket("/dispatch hl.dsp.workspace.change_id({ workspace = \"101\", id = -1 })"));        // bad id
    NOK(getFromSocket("/dispatch hl.dsp.workspace.change_id({ workspace = \"101\", id = \"abc\" })"));   // bad id
    NOK(getFromSocket("/dispatch hl.dsp.workspace.change_id({ workspace = \"101\" })"));                 // no target
    NOK(getFromSocket("/dispatch hl.dsp.workspace.change_id({ workspace = \"102\", id = 200 })"));       // source doesn't exist
    NOK(getFromSocket("/dispatch hl.dsp.workspace.change_id({ workspace = \"101\", id = 150 })"));       // occupied
    NOK(getFromSocket("/dispatch hl.dsp.workspace.change_id({ workspace = \"name:coce\", id = 105 })")); // bad source

    {
        auto str = getFromSocket("/activeworkspace");
        ASSERT_CONTAINS(str, "workspace 101 (101)");
    }

    OK(getFromSocket("/dispatch hl.dsp.workspace.rename({ workspace = \"101\", name = \"vaxry_was_here\" })"));

    {
        auto str = getFromSocket("/activeworkspace");
        ASSERT_CONTAINS(str, "workspace 101 (vaxry_was_here)");
    }

    OK(getFromSocket("/dispatch hl.dsp.workspace.change_id({ workspace = \"101\", id = 102 })"));

    {
        auto str = getFromSocket("/activeworkspace");
        ASSERT_CONTAINS(str, "workspace 102 (vaxry_was_here)");
    }
}

TEST_CASE(workspaceRenameEmitsGlobalEvent) {
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '5201' })"));
    SPAWN_KITTY("workspace_rename_event");

    OK(getFromSocket("/eval hl.plugin.test.expect_workspace_rename_event('5201', 'renamed_by_event_test')"));
    ASSERT_CONTAINS(getFromSocket("/activeworkspace"), "workspace 5201 (renamed_by_event_test)");

    Tests::killAllWindows();
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '1' })"));
}

TEST_CASE(windowAtExplicitWorkspace) {
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '5101' })"));
    SPAWN_KITTY("hit_workspace_tiled");
    SPAWN_KITTY("hit_workspace_floating");
    OK(getFromSocket("/dispatch hl.dsp.window.float({ action = 'set', window = 'class:hit_workspace_floating' })"));
    OK(getFromSocket("/dispatch hl.dsp.window.resize({ x = 300, y = 300, window = 'class:hit_workspace_floating' })"));
    OK(getFromSocket("/dispatch hl.dsp.window.move({ x = 300, y = 300, window = 'class:hit_workspace_floating' })"));

    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '5102' })"));
    SPAWN_KITTY("hit_workspace_visible");

    OK(getFromSocket("/eval hl.plugin.test.expect_window_at_workspace('5101', 400, 400, 'hit_workspace_floating')"));
    OK(getFromSocket("/eval hl.plugin.test.expect_window_at_workspace('5101', 400, 400, 'hit_workspace_tiled', 'hit_workspace_floating')"));
    OK(getFromSocket("/eval hl.plugin.test.expect_window_at_workspace('5102', 400, 400, 'hit_workspace_visible')"));

    Tests::killAllWindows();
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '1' })"));
}

TEST_CASE(borderGrabBandDoesNotStealOverlappingWindowHit) {
    // resize_on_border is off in the test config. Enable a deterministic band:
    // border_size 2 + extend 50 = 52px around each floating window.
    OK(getFromSocket("/eval hl.config({ general = { resize_on_border = true, border_size = 2, extend_border_grab_area = 50 } })"));

    CScopeGuard guard = {[&]() {
        OK(getFromSocket("/eval hl.config({ general = { resize_on_border = false, extend_border_grab_area = 15 } })"));
        Tests::killAllWindows();
        OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '1' })"));
    }};

    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '5307' })"));
    SPAWN_KITTY("band_lower");
    SPAWN_KITTY("band_upper");
    OK(getFromSocket("/dispatch hl.dsp.window.float({ action = 'set', window = 'class:band_lower' })"));
    OK(getFromSocket("/dispatch hl.dsp.window.float({ action = 'set', window = 'class:band_upper' })"));
    OK(getFromSocket("/dispatch hl.dsp.window.resize({ x = 400, y = 400, window = 'class:band_lower' })"));
    OK(getFromSocket("/dispatch hl.dsp.window.move({ x = 100, y = 100, window = 'class:band_lower' })"));
    OK(getFromSocket("/dispatch hl.dsp.window.resize({ x = 400, y = 400, window = 'class:band_upper' })"));
    OK(getFromSocket("/dispatch hl.dsp.window.move({ x = 520, y = 100, window = 'class:band_upper' })"));

    // band_upper's grab band starts at x=468, band_lower's real box ends at x=500.
    // (480, 300) is inside the band but outside band_upper's real box, and inside
    // band_lower's real box: the lower window must win the hit.
    OK(getFromSocket("/eval hl.plugin.test.expect_window_at_workspace('5307', 480, 300, 'band_lower')"));

    // A pure band hit over empty space must still hit the window so that
    // resize-on-border keeps working.
    OK(getFromSocket("/eval hl.plugin.test.expect_window_at_workspace('5307', 510, 60, 'band_upper')"));
}

TEST_CASE(specialBandGrabNotSuppressedByRegularWorkspaceWindow) {
    // resize_on_border is off in the test config. Enable a deterministic band:
    // border_size 2 + extend 50 = 52px around each floating window. special_fallthrough
    // is off by default, so a special workspace is hit-tested on its own.
    OK(getFromSocket("/eval hl.config({ general = { resize_on_border = true, border_size = 2, extend_border_grab_area = 50 } })"));

    CScopeGuard guard = {[&]() {
        OK(getFromSocket("/eval hl.config({ general = { resize_on_border = false, extend_border_grab_area = 15 } })"));
        Tests::killAllWindows();
        if (getFromSocket("/monitors").contains("(special:band)"))
            OK(getFromSocket("/dispatch hl.dsp.workspace.toggle_special('band')"));
        OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '1' })"));
    }};

    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '5308' })"));
    // stays tiled and fills the work area: its real box underlies the probes below
    SPAWN_KITTY("special_band_tiled");

    SPAWN_KITTY("special_band_low");
    OK(getFromSocket("/dispatch hl.dsp.window.float({ action = 'set', window = 'class:special_band_low' })"));
    OK(getFromSocket("/dispatch hl.dsp.window.resize({ x = 400, y = 400, window = 'class:special_band_low' })"));
    OK(getFromSocket("/dispatch hl.dsp.window.move({ workspace = 'special:band', follow = false, window = 'class:special_band_low' })"));
    OK(getFromSocket("/dispatch hl.dsp.window.move({ x = 100, y = 300, window = 'class:special_band_low' })"));

    SPAWN_KITTY("special_band_up");
    OK(getFromSocket("/dispatch hl.dsp.window.float({ action = 'set', window = 'class:special_band_up' })"));
    OK(getFromSocket("/dispatch hl.dsp.window.resize({ x = 400, y = 400, window = 'class:special_band_up' })"));
    OK(getFromSocket("/dispatch hl.dsp.window.move({ workspace = 'special:band', follow = false, window = 'class:special_band_up' })"));
    OK(getFromSocket("/dispatch hl.dsp.window.move({ x = 520, y = 100, window = 'class:special_band_up' })"));
    OK(getFromSocket("/dispatch hl.dsp.workspace.toggle_special('band')"));

    // moving a window onto a workspace animates it into place and the probes hit-test the
    // current box: give the moves above time to land before probing
    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    // special_band_up's grab band starts at x=468. (480, 220) is inside the band but
    // outside both floating real boxes; only the tiled window's real box lies underneath,
    // and it lives on the regular workspace where this special-only hit test can never
    // return it, so it must not suppress the band hit.
    OK(getFromSocket("/eval hl.plugin.test.expect_window_at_workspace('special:band', 480, 220, 'special_band_up')"));

    // (480, 350) is inside the band and inside special_band_low's real box: an in-scope
    // real box still wins over the band.
    OK(getFromSocket("/eval hl.plugin.test.expect_window_at_workspace('special:band', 480, 350, 'special_band_low')"));
}

TEST_CASE(workspaceChangeIDUpdatesRules) {
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = \"200\" })"));

    {
        auto str = getFromSocket("/activeworkspace");
        ASSERT_CONTAINS(str, "workspace 200 (200)");
    }

    OK(getFromSocket("r/eval hl.workspace_rule({ workspace = '201', gaps_out = { top = 40, right = 40, bottom = 40, left = 40 } })"));

    SPAWN_KITTY("a");

    {
        auto str = getFromSocket("/activewindow");
        ASSERT_CONTAINS(str, "at: 22,22");
    }

    OK(getFromSocket("/dispatch hl.dsp.workspace.change_id({ workspace = \"200\", id = 201 })"));

    Tests::sync();

    {
        auto str = getFromSocket("/activewindow");
        ASSERT_CONTAINS(str, "at: 42,42");
    }
}

TEST_CASE(workspaceRenameDoesNotChangeAddress) {
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = \"200\" })"));

    {
        auto str = getFromSocket("/activeworkspace");
        ASSERT_CONTAINS(str, "workspace 200 (200)");
    }

    OK(getFromSocket("r/eval hl.workspace_rule({ workspace = 'name:vaxry', gaps_out = { top = 40, right = 40, bottom = 40, left = 40 } })"));

    SPAWN_KITTY("a");

    {
        auto str = getFromSocket("/activewindow");
        ASSERT_CONTAINS(str, "at: 22,22");
    }

    OK(getFromSocket("/dispatch hl.dsp.workspace.rename({ workspace = \"200\", name = \"vaxry\" })"));

    Tests::sync();

    {
        auto str = getFromSocket("/activewindow");
        ASSERT_CONTAINS(str, "at: 22,22");
    }
}

TEST_CASE(workspaceRulesMatchBareAddressableNames) {
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = 'name:vaxry' })"));
    ASSERT_CONTAINS(getFromSocket("/activeworkspace"), "workspace vaxry (vaxry)");

    OK(getFromSocket("r/eval hl.workspace_rule({ workspace = 'vaxry', gaps_out = { top = 40, right = 40, bottom = 40, left = 40 } })"));

    SPAWN_KITTY("a");
    ASSERT_CONTAINS(getFromSocket("/activewindow"), "at: 42,42");

    OK(getFromSocket("/dispatch hl.dsp.workspace.rename({ workspace = 'vaxry', name = 'renamed' })"));
    Tests::sync();

    ASSERT_CONTAINS(getFromSocket("/activeworkspace"), "workspace vaxry (renamed)");
    ASSERT_CONTAINS(getFromSocket("/activewindow"), "at: 42,42");
}

TEST_CASE(luaGetWorkspace) {
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = 'name:test' })"));
    {
        auto str = getFromSocket("/activeworkspace");
        ASSERT_CONTAINS(str, "workspace test (test)");
    }
    SPAWN_KITTY("a");

    ASSERT(getFromSocket("/repl hl.get_workspace('name:test')"), "HL.Workspace(test:test)");
    ASSERT(getFromSocket("/repl hl.get_workspace('test')"), "HL.Workspace(test:test)");
    ASSERT(getFromSocket("/repl hl.get_workspace('name:test') == hl.get_active_workspace()"), "true");
    ASSERT(getFromSocket("/repl hl.get_workspace('test') == hl.get_active_workspace()"), "true");
    ASSERT(getFromSocket("/repl type(hl.get_active_workspace().id)"), "nil");

    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = 1})"));
    {
        auto str = getFromSocket("/activeworkspace");
        ASSERT_CONTAINS(str, "workspace 1 (1)");
    }
    ASSERT(getFromSocket("/repl hl.get_active_workspace().id"), "1");
    ASSERT(getFromSocket("/repl math.type(hl.get_active_workspace().id)"), "integer");

    ASSERT(getFromSocket("/repl hl.get_workspace('e-1')"), "HL.Workspace(test:test)");
    ASSERT(getFromSocket("/repl hl.get_workspace('r+1')"), "nil");
    ASSERT(getFromSocket("/repl hl.get_workspace(42)"), "nil");
}

SUBTEST(luaSetWorkspaceCreate) {
    // set up monitor 2, the workspace donor for future tests
    NLog::log("{}Creating four new workspaces on monitor 2", Colors::YELLOW);

    OK(getFromSocket("/dispatch hl.dsp.focus({ monitor = M2 })"));
    ASSERT_CONTAINS(getFromSocket("/activeworkspace"), "on monitor HEADLESS-3:");

    OK(getFromSocket("/eval M2:set_workspace(100)"));
    SPAWN_KITTY("ws100");
    OK(getFromSocket("/eval M2:set_workspace(101)"));
    SPAWN_KITTY("ws101");

    const auto workspaces = getFromSocket("/workspaces");
    ASSERT_CONTAINS(workspaces, "workspace 100 (100) on monitor HEADLESS-3:");
    ASSERT_CONTAINS(workspaces, "workspace 101 (101) on monitor HEADLESS-3:");

    OK(getFromSocket("/dispatch hl.dsp.focus({ monitor = 'HEADLESS-2' })"));
    ASSERT_CONTAINS(getFromSocket("/activeworkspace"), "on monitor HEADLESS-2:");
}

SUBTEST(luaSetWorkspaceInactiveToFocused) {
    NLog::log("{}Setting focused monitor 1 to a workspace currently inactive on monitor 2", Colors::YELLOW);

    // steal workspace 100 from monitor 2
    OK(getFromSocket("/eval M1:set_workspace(100)"));
    ASSERT_CONTAINS(getFromSocket("/activewindow"), "class: ws100");
    ASSERT_CONTAINS(getFromSocket("/activeworkspace"), "workspace 100 (100) on monitor HEADLESS-2:");

    // should leave workspace 101 active on monitor 2
    OK(getFromSocket("/dispatch hl.dsp.focus({ monitor = 'HEADLESS-3' })"));
    ASSERT_CONTAINS(getFromSocket("/activeworkspace"), "workspace 101 (101) on monitor HEADLESS-3:");

    OK(getFromSocket("/dispatch hl.dsp.focus({ monitor = 'HEADLESS-2' })"));
}

SUBTEST(luaSetWorkspaceActiveToFocused) {
    NLog::log("{}Setting focused monitor 1 to a workspace currently active on monitor 2", Colors::YELLOW);

    // steal workspace 101 from monitor 2
    OK(getFromSocket("/eval M1:set_workspace(101)"));
    ASSERT_CONTAINS(getFromSocket("/activewindow"), "class: ws101");
    ASSERT_CONTAINS(getFromSocket("/activeworkspace"), "workspace 101 (101) on monitor HEADLESS-2:");

    // should create workspace 2 on monitor 2
    OK(getFromSocket("/dispatch hl.dsp.focus({ monitor = 'HEADLESS-3' })"));
    ASSERT_CONTAINS(getFromSocket("/activeworkspace"), "workspace 2 (2) on monitor HEADLESS-3:");

    OK(getFromSocket("/dispatch hl.dsp.focus({ monitor = 'HEADLESS-2' })"));
}

SUBTEST(luaSetWorkspaceInactiveToUnfocused) {
    NLog::log("{}Setting unfocused monitor 2 to a workspace currently inactive on monitor 1", Colors::YELLOW);

    // steal workspace 100 from monitor 1
    OK(getFromSocket("/eval M2:set_workspace(100)"));
    ASSERT_CONTAINS(getFromSocket("/activewindow"), "class: ws101");
    ASSERT_CONTAINS(getFromSocket("/activeworkspace"), "workspace 101 (101) on monitor HEADLESS-2:");

    // should make workspace 100 active on monitor 2
    OK(getFromSocket("/dispatch hl.dsp.focus({ monitor = 'HEADLESS-3' })"));
    ASSERT_CONTAINS(getFromSocket("/activeworkspace"), "workspace 100 (100) on monitor HEADLESS-3:");

    OK(getFromSocket("/dispatch hl.dsp.focus({ monitor = 'HEADLESS-2' })"));
}

SUBTEST(luaSetWorkspaceActiveToUnfocused) {
    NLog::log("{}Setting unfocused monitor 2 to a workspace currently active on monitor 1", Colors::YELLOW);

    // steal workspace 101 from monitor 1
    OK(getFromSocket("/eval M2:set_workspace(101)"));
    ASSERT_CONTAINS(getFromSocket("/activewindow"), "class: ws1");
    ASSERT_CONTAINS(getFromSocket("/activeworkspace"), "workspace 1 (1) on monitor HEADLESS-2:");

    // should make workspace 101 active on monitor 2
    OK(getFromSocket("/dispatch hl.dsp.focus({ monitor = 'HEADLESS-3' })"));
    ASSERT_CONTAINS(getFromSocket("/activeworkspace"), "workspace 101 (101) on monitor HEADLESS-3:");

    OK(getFromSocket("/dispatch hl.dsp.focus({ monitor = 'HEADLESS-2' })"));
}

SUBTEST(luaSetWorkspaceUnfocusedRelative) {
    NLog::log("{}Setting unfocused monitor 2 via a relative workspace selector", Colors::YELLOW);

    // relative workspace selector should be relative to the targeted monitor
    OK(getFromSocket("/eval M2:set_workspace('m-1')"));

    OK(getFromSocket("/dispatch hl.dsp.focus({ monitor = 'HEADLESS-3' })"));
    ASSERT_CONTAINS(getFromSocket("/activewindow"), "class: ws100");
    ASSERT_CONTAINS(getFromSocket("/activeworkspace"), "workspace 100 (100) on monitor HEADLESS-3:");

    OK(getFromSocket("/dispatch hl.dsp.focus({ monitor = 'HEADLESS-2' })"));
}

TEST_CASE(luaSetWorkspace) {
    // add a new monitor
    NLog::log("{}Adding a new monitor", Colors::YELLOW);
    ASSERT(getFromSocket("/output create headless HEADLESS-3"), "ok");

    // should take workspace 2
    {
        auto str = getFromSocket("/monitors");
        ASSERT_CONTAINS(str, "active workspace: 2 (2)");
        ASSERT_CONTAINS(str, "active workspace: 1 (1)");
        ASSERT_CONTAINS(str, "HEADLESS-3");
    }

    // plonk a recognizable window on the first monitor
    OK(getFromSocket("/dispatch hl.dsp.focus({ monitor = 'HEADLESS-2' })"));
    SPAWN_KITTY("ws1");
    {
        auto str = getFromSocket("/activewindow");
        ASSERT_CONTAINS(str, "monitor: 1");
        ASSERT_CONTAINS(str, "workspace: 1 (1)");
    }

    // for use in subtests
    OK(getFromSocket("/eval M1 = hl.get_monitors()[1]"));
    OK(getFromSocket("/eval M2 = hl.get_monitors()[2]"));

    // order very much matters for these
    CALL_SUBTEST(luaSetWorkspaceCreate);
    CALL_SUBTEST(luaSetWorkspaceInactiveToFocused);
    CALL_SUBTEST(luaSetWorkspaceActiveToFocused);
    CALL_SUBTEST(luaSetWorkspaceInactiveToUnfocused);
    CALL_SUBTEST(luaSetWorkspaceActiveToUnfocused);
    CALL_SUBTEST(luaSetWorkspaceUnfocusedRelative);

    // clean up
    Tests::killAllWindows();
    OK(getFromSocket("/output remove HEADLESS-3"));
}

TEST_CASE(luaSetSpecialWorkspace) {
    static constexpr const char* SECOND_MONITOR = "HEADLESS-3";

    CScopeGuard                  guard = {[&]() {
        if (getFromSocket("/monitors all").contains(SECOND_MONITOR))
            getFromSocket(std::format("/output remove {}", SECOND_MONITOR));
    }};

    // add a new monitor
    NLog::log("{}Adding a new monitor", Colors::YELLOW);
    ASSERT(getFromSocket(std::format("/output create headless {}", SECOND_MONITOR)), "ok");
    ASSERT(waitForMonitorListed(SECOND_MONITOR, true), true);

    // should take workspace 2
    {
        auto str = getFromSocket("/monitors");
        ASSERT_CONTAINS(str, "active workspace: 2 (2)");
        ASSERT_CONTAINS(str, "active workspace: 1 (1)");
        ASSERT_CONTAINS(str, "HEADLESS-3");
    }

    // for ease of access
    OK(getFromSocket("/eval M1 = hl.get_monitor('HEADLESS-2')"));
    OK(getFromSocket(std::format("/eval M2 = hl.get_monitor('{}')", SECOND_MONITOR)));

    // special workspace with a window
    NLog::log("{}Setting special workspace on active monitor", Colors::YELLOW);
    OK(getFromSocket("/eval M1:set_special_workspace(1)"));
    SPAWN_KITTY("a");
    {
        auto str = getFromSocket("/activewindow");
        ASSERT(getFromSocket("/repl hl.get_active_window().monitor == M1"), "true");
        ASSERT_CONTAINS(str, "workspace: special:1 (special:1)");
    }

    // new special workspace on unfocused monitor
    NLog::log("{}Setting special workspace on inactive monitor", Colors::YELLOW);
    OK(getFromSocket("/eval M2:set_special_workspace(2)"));
    ASSERT_CONTAINS(getFromSocket("/workspaces"), "workspace special:2 (special:2) on monitor HEADLESS-3:");

    // move focused special to unfocused monitor
    NLog::log("{}Moving active special workspace to inactive monitor", Colors::YELLOW);
    OK(getFromSocket("/eval M2:set_special_workspace(1)"));
    ASSERT_CONTAINS(getFromSocket("/activeworkspace"), "workspace 1 (1) on monitor HEADLESS-2:");
    OK(getFromSocket("/dispatch hl.dsp.focus({ monitor = 'HEADLESS-3' })"));
    {
        auto str = getFromSocket("/activewindow");
        ASSERT(getFromSocket("/repl hl.get_active_window().monitor == M2"), "true");
        ASSERT_CONTAINS(str, "workspace: special:1 (special:1)");
    }
    OK(getFromSocket("/dispatch hl.dsp.focus({ monitor = 'HEADLESS-2' })"));

    // unset special workspace on unfocused monitor
    NLog::log("{}Clearing special workspace on inactive monitor", Colors::YELLOW);
    OK(getFromSocket("/eval M2:set_special_workspace(nil)"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ monitor = 'HEADLESS-3' })"));
    ASSERT_CONTAINS(getFromSocket("/activeworkspace"), "workspace 2 (2) on monitor HEADLESS-3:");
    OK(getFromSocket("/dispatch hl.dsp.focus({ monitor = 'HEADLESS-2' })"));

    // clean up
    Tests::killAllWindows();
    OK(getFromSocket(std::format("/output remove {}", SECOND_MONITOR)));
    ASSERT(waitForMonitorListed(SECOND_MONITOR, false), true);
}

TEST_CASE(workspacesDistinctTiledAndFloatGaps) {
    OK(getFromSocket("/eval hl.workspace_rule({ workspace = 'name:workspacesDistinctTiledAndFloatGaps', gaps_out = 200, float_gaps = 10, no_border = true })"));
    OK(getFromSocket("/eval hl.window_rule({ match = { workspace = 'name:workspacesDistinctTiledAndFloatGaps', class = 'workspacesDistinctTiledAndFloatGaps' }, float = true })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = 'name:workspacesDistinctTiledAndFloatGaps' })"));
    SPAWN_KITTY("kitty");
    ASSERT(getFromSocket("r/repl hl.get_active_window().at.x == 200"), "true");
    SPAWN_KITTY("workspacesDistinctTiledAndFloatGaps");
    OK(getFromSocket("/dispatch hl.dsp.window.move({ direction = 'l' })"));
    ASSERT(getFromSocket("r/repl hl.get_active_window().at.x == 10"), "true");
}

SUBTEST(switchWorkspaceAndCheckActiveWindowFocusIsLostAndRestored) {
    std::string resp1 = Tests::getWindowID(getFromSocket("/activewindow"));
    ASSERT_NOT("Invalid", resp1);

    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = 2 })"));
    std::string resp2 = getFromSocket("/activewindow");
    EXPECT("Invalid", resp2);
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = \"previous\" })"));
    resp2 = getFromSocket("/activewindow");
    ASSERT(resp1, Tests::getWindowID(resp2));
}

TEST_CASE(workspaceSwitchUnfocusesWindowFromOldWorkspace) {
    SPAWN_KITTY("a");
    for (int followMouse = 0; followMouse <= 3; ++followMouse) {
        NLog::blue("Setting follow_mouse = {}", followMouse);
        OK(getFromSocket(std::format("/eval hl.config({{ input = {{ follow_mouse = {} }} }})", followMouse)));
        CALL_SUBTEST(switchWorkspaceAndCheckActiveWindowFocusIsLostAndRestored);
    }

    Tests::killAllWindows();
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '1' })"));
    OK(getFromSocket("/eval hl.workspace_rule({ workspace = '2', monitor = 'HEADLESS-1' })"));
    OK(getFromSocket("/output create headless HEADLESS-1"));
    CScopeGuard guard = {[this]() { OK(getFromSocket("/output remove HEADLESS-1")); }};

    std::string resp = getFromSocket("/activeworkspace");
    ASSERT_CONTAINS(resp, "workspace 1 (");
    SPAWN_KITTY("a");
    for (int followMouse = 0; followMouse <= 3; ++followMouse) {
        NLog::blue("Setting follow_mouse = {}", followMouse);
        OK(getFromSocket(std::format("/eval hl.config({{ input = {{ follow_mouse = {} }} }})", followMouse)));
        CALL_SUBTEST(switchWorkspaceAndCheckActiveWindowFocusIsLostAndRestored);
    }
}

TEST_CASE(luaFocusCreatesBareNamedWorkspace) {
    ASSERT(getFromSocket("/repl hl.get_workspace('hi')"), "nil");
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = 'hi' })"));
    ASSERT_CONTAINS(getFromSocket("/activeworkspace"), "workspace hi (hi)");
}

TEST_CASE(workspaceOnCreatedEmpty) {
    OK(getFromSocket("/eval hl.workspace_rule({ workspace = 2, on_created_empty = 'kitty' })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = 2 })"));
    Tests::waitUntilWindowsN(1);
    ASSERT(Tests::windowCount(), 1);
}

SUBTEST(workspaceCreateEventFocus) {
    // switch to a new workspace
    NLog::log("{}Focusing a new workspace", Colors::YELLOW);
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = 2 })"));

    // should have a kitty window appear on it
    {
        Tests::waitUntilWindowsN(1);
        auto str = getFromSocket("/activeworkspace");
        ASSERT_CONTAINS(str, "workspace 2 (2) on monitor HEADLESS-2:");
        ASSERT_CONTAINS(str, "windows: 1");
    }

    // clean up
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = 1 })"));
    Tests::waitUntilWindowsN(2);
    Tests::killAllWindows();
}

SUBTEST(workspaceCreateEventSilent) {
    // spawn window to a new workspace, without focusing
    NLog::log("{}Spawning window on a new workspace", Colors::YELLOW);
    OK(getFromSocket("/dispatch hl.dsp.exec_cmd('kitty', { workspace = '2 silent' })"));

    // should have a kitty window appear on it, and another from the event handler
    {
        Tests::waitUntilWindowsN(2);
        auto str = getFromSocket("/workspaces");
        ASSERT_CONTAINS(str, "workspace 2 (2) on monitor HEADLESS-2:");
        ASSERT_CONTAINS(str, "windows: 2");
    }

    // clean up
    Tests::killAllWindows();
}

SUBTEST(workspaceCreateEventSpecial) {
    // create a special workspace
    NLog::log("{}Focusing a special workspace", Colors::YELLOW);
    OK(getFromSocket("/dispatch hl.dsp.workspace.toggle_special()"));

    // should have a kitty window appear on it
    {
        Tests::waitUntilWindowsN(1);
        int counter = 0;
        while (getFromSocket("/repl hl.get_active_special_workspace().windows") != "1") {
            counter++;
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            if (counter > 50) {
                std::println("{}Timed out waiting for windows", Colors::RED);
                MARK_TEST_FAILED_SILENT();
                return;
            }
        }
        LOG_OK("Got a window on special workspace{}", "");
        ASSERT(getFromSocket("/repl hl.get_active_special_workspace().name"), "special:special");
        ASSERT(getFromSocket("/repl hl.get_active_special_workspace().monitor.name"), "HEADLESS-2");
    }

    // clean up
    OK(getFromSocket("/dispatch hl.dsp.workspace.toggle_special()"));
    Tests::killAllWindows();
}

SUBTEST(workspaceCreateEventNewMonitor) {
    static constexpr const char* SECOND_MONITOR = "HEADLESS-3";

    // set up a persistent workspace on the second monitor
    OK(getFromSocket(std::format("/eval rule = hl.workspace_rule({{ workspace = 'persistent', monitor = '{}', persistent = true }})", SECOND_MONITOR)));

    // add a new monitor
    NLog::log("{}Adding a new monitor", Colors::YELLOW);
    OK(getFromSocket(std::format("/output create headless {}", SECOND_MONITOR)));

    // each workspace should have a kitty window appear on it
    {
        Tests::waitUntilWindowsN(2);
        auto str = getFromSocket("/workspaces");
        ASSERT_CONTAINS(str, std::format("workspace 2 (2) on monitor {}:", SECOND_MONITOR));
        ASSERT_CONTAINS(str, std::format("workspace persistent (persistent) on monitor {}:", SECOND_MONITOR));
        ASSERT_COUNT_STRING(str, "windows: 1", 2);
    }

    // clean up
    Tests::killAllWindows();
    OK(getFromSocket("/eval rule:set_enabled(false)"));
    OK(getFromSocket(std::format("/output remove {}", SECOND_MONITOR)));
    ASSERT(waitForMonitorListed(SECOND_MONITOR, false), true);

    // make sure removing the monitor didn't spawn a workspace and trigger the event
    ASSERT(Tests::windowCount(), 0);
}

SUBTEST(workspaceCreateEventLuaMethods) {
    // focus a new workspace with Lua
    NLog::log("{}Setting normal workspace with Lua", Colors::YELLOW);
    OK(getFromSocket("/eval hl.get_active_monitor():set_workspace(2)"));

    // should have a kitty window appear on it
    {
        Tests::waitUntilWindowsN(1);
        auto str = getFromSocket("/activeworkspace");
        ASSERT_CONTAINS(str, "workspace 2 (2) on monitor HEADLESS-2:");
        ASSERT_CONTAINS(str, "windows: 1");
    }

    // and a special workspace
    NLog::log("{}Setting special workspace with Lua", Colors::YELLOW);
    OK(getFromSocket("/eval hl.get_active_monitor():set_special_workspace('asdf')"));

    // should have a kitty window appear on it
    {
        Tests::waitUntilWindowsN(2);
        ASSERT(getFromSocket("/repl hl.get_active_special_workspace().addressable_name"), "special:asdf");
        ASSERT(getFromSocket("/repl hl.get_active_special_workspace().windows"), "1");
    }

    // clean up
    OK(getFromSocket("/eval hl.get_active_monitor():set_special_workspace(nil)"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = 1 })"));
    Tests::waitUntilWindowsN(3);
    Tests::killAllWindows();
}

TEST_CASE(workspaceCreateEvents) {
    // event handler to put a kitty instance on new workspaces
    OK(getFromSocket("/eval hl.on('workspace.created', function(ws) hl.exec_cmd('kitty', { workspace = ws.addressable_name..' silent' }) end)"));

    CALL_SUBTEST(workspaceCreateEventFocus);
    CALL_SUBTEST(workspaceCreateEventSilent);
    CALL_SUBTEST(workspaceCreateEventSpecial);
    CALL_SUBTEST(workspaceCreateEventNewMonitor);
    CALL_SUBTEST(workspaceCreateEventLuaMethods);
}

TEST_CASE(workspaceLastFocusedWindowRetention) {
    // move to workspace `1`
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '1' })"));

    // creates 2 tiled (T_1, T_2) and 2 floating (F_1, F_2) windows on the focused workspace
    auto spawnWindows = [&]() {
        SPAWN_KITTY("T_1");
        SPAWN_KITTY("T_2");

        SPAWN_KITTY("F_1");
        OK(getFromSocket("/dispatch hl.dsp.window.float({ action = 'set', window = 'class:F_1' })"));
        SPAWN_KITTY("F_2");
        OK(getFromSocket("/dispatch hl.dsp.window.float({ action = 'set', window = 'class:F_2' })"));
    };

    // remember a point inside the window `cls` (call while its workspace is visible)
    auto captureCursorTarget = [&](const std::string& cls) {
        OK(getFromSocket(std::format("/eval local w = hl.get_window('class:^{}$'); _G.retention_cx = w.at.x + 10; _G.retention_cy = w.at.y + 10", cls)));
    };

    // put the cursor on the remembered point (call while on the other workspace)
    auto moveCursorToTarget = [&]() { OK(getFromSocket("/dispatch hl.dsp.cursor.move({ x = _G.retention_cx, y = _G.retention_cy })")); };

    spawnWindows();

    // normal workspace <--> normal workspace

    // tiled test: cursor ends up over T_2, T_1 must still be focused
    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:T_1' })"));
    captureCursorTarget("T_2");
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '2' })"));
    moveCursorToTarget();
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '1' })"));
    EXPECT_CONTAINS(getFromSocket("/activewindow"), "class: T_1");

    // floating test: cursor ends up over F_2, F_1 must still be focused
    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:F_1' })"));
    captureCursorTarget("F_2");
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '2' })"));
    moveCursorToTarget();
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '1' })"));
    EXPECT_CONTAINS(getFromSocket("/activewindow"), "class: F_1");

    // normal workspace <--> special workspace (windows stay on workspace 1)

    // tiled test
    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:T_1' })"));
    captureCursorTarget("T_2");
    OK(getFromSocket("/dispatch hl.dsp.workspace.toggle_special('retention_a')"));
    moveCursorToTarget();
    OK(getFromSocket("/dispatch hl.dsp.workspace.toggle_special('retention_a')"));
    EXPECT_CONTAINS(getFromSocket("/activewindow"), "class: T_1");

    // floating test
    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:F_1' })"));
    captureCursorTarget("F_2");
    OK(getFromSocket("/dispatch hl.dsp.workspace.toggle_special('retention_a')"));
    moveCursorToTarget();
    OK(getFromSocket("/dispatch hl.dsp.workspace.toggle_special('retention_a')"));
    EXPECT_CONTAINS(getFromSocket("/activewindow"), "class: F_1");

    // special workspace <--> special workspace (windows live on special:retention_a)

    // class names repeat, so get rid of the workspace 1 windows first
    Tests::killAllWindows();
    ASSERT(Tests::windowCount(), 0);

    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = 'special:retention_a' })"));
    spawnWindows();

    // tiled test
    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:T_1' })"));
    captureCursorTarget("T_2");
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = 'special:retention_b' })"));
    moveCursorToTarget();
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = 'special:retention_a' })"));
    EXPECT_CONTAINS(getFromSocket("/activewindow"), "class: T_1");

    // floating test
    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:F_1' })"));
    captureCursorTarget("F_2");
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = 'special:retention_b' })"));
    moveCursorToTarget();
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = 'special:retention_a' })"));
    EXPECT_CONTAINS(getFromSocket("/activewindow"), "class: F_1");
}

TEST_CASE(workspaceShowWithoutFocussingMonitor) {
    static constexpr const char* SECOND_MONITOR = "HEADLESS-3";

    CScopeGuard                  guard = {[&]() {
        if (getFromSocket("/monitors all").contains(SECOND_MONITOR))
            getFromSocket(std::format("/output remove {}", SECOND_MONITOR));
    }};

    // add a new monitor
    NLog::log("{}Adding a new monitor", Colors::YELLOW);
    ASSERT(getFromSocket(std::format("/output create headless {}", SECOND_MONITOR)), "ok");
    ASSERT(waitForMonitorListed(SECOND_MONITOR, true), true);

    // Workspaces '10' and '11' are bound to 'HEADLESS-2' monitor.
    OK(getFromSocket("/eval hl.workspace_rule({ workspace = '10', monitor = 'HEADLESS-2' })"));
    OK(getFromSocket("/eval hl.workspace_rule({ workspace = '11', monitor = 'HEADLESS-2' })"));

    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '10' })"));
    SPAWN_KITTY("a");
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '11' })"));
    SPAWN_KITTY("a");

    OK(getFromSocket(std::format("/dispatch hl.dsp.focus({{ monitor = '{}' }})", SECOND_MONITOR)));

    OK(getFromSocket("/dispatch hl.dsp.workspace.show({ workspace = '10' })"));
    {
        auto str = getFromSocket("/activeworkspace");
        // Showing the workspace '10' should not focus 'HEADLESS-2'.
        EXPECT_CONTAINS(str, SECOND_MONITOR);
        EXPECT_NOT_CONTAINS(str, "workspace 10 (10)");
    }

    OK(getFromSocket("/dispatch hl.dsp.workspace.show({ workspace = '11' })"));
    {
        auto str = getFromSocket("/activeworkspace");
        // Showing the workspace '11' should not focus 'HEADLESS-2'.
        EXPECT_CONTAINS(str, SECOND_MONITOR);
        EXPECT_NOT_CONTAINS(str, "workspace 11 (11)");
    }

    NLog::log("{}Killing all windows", Colors::YELLOW);
    Tests::killAllWindows();
    OK(getFromSocket(std::format("/output remove {}", SECOND_MONITOR)));
}
