#include "../shared.hpp"
#include "../../shared.hpp"
#include "../../hyprctlCompat.hpp"
#include "tests.hpp"

#include <chrono>
#include <format>
#include <thread>

#include <hyprutils/utils/ScopeGuard.hpp>

using namespace Hyprutils::Utils;

static bool waitForMonitor(const char* name) {
    for (int i = 0; i < 50; ++i) {
        if (getFromSocket("/monitors").contains(name))
            return true;

        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    return false;
}

static bool waitForMonitorRemoved(const char* name) {
    for (int i = 0; i < 50; ++i) {
        if (!getFromSocket("/monitors").contains(name))
            return true;

        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    return false;
}

TEST_CASE(single_window_aspect_ratio) {
    OK(getFromSocket("/eval hl.config({ layout = { single_window_aspect_ratio = '1 1' } })"));

    SPAWN_KITTY("a");

    {
        auto str = getFromSocket("/activewindow");
        EXPECT_CONTAINS(str, "at: 442,22");
        EXPECT_CONTAINS(str, "size: 1036,1036");
    }

    SPAWN_KITTY("a");

    OK(getFromSocket("/dispatch hl.dsp.window.kill({ window = 'activewindow' })"));

    Tests::waitUntilWindowsN(1);

    {
        auto str = getFromSocket("/activewindow");
        EXPECT_CONTAINS(str, "at: 442,22");
        EXPECT_CONTAINS(str, "size: 1036,1036");
    }

    // don't use swar on maximized
    OK(getFromSocket("/dispatch hl.dsp.window.fullscreen({ mode = 'maximized' })"));

    {
        auto str = getFromSocket("/activewindow");
        EXPECT_CONTAINS(str, "at: 22,22");
        EXPECT_CONTAINS(str, "size: 1876,1036");
    }
}

TEST_CASE(single_window_aspect_ratio_workspace) {
    OK(getFromSocket("/eval hl.window_rule({ name = 'hyprtester-aspect-workspace', match = { class = '^ws_aspect_[ab]$' }, suppress_event = 'maximize' })"));
    OK(getFromSocket("/eval hl.workspace_rule({ workspace = '1', single_window_aspect_ratio = '1 1' })"));

    SPAWN_KITTY("ws_aspect_a");

    {
        auto str = getFromSocket("/activewindow");
        EXPECT_CONTAINS(str, "class: ws_aspect_a");
        EXPECT_CONTAINS(str, "at: 442,22");
        EXPECT_CONTAINS(str, "size: 1036,1036");
    }

    // A workspace without the rule keeps following the global option, which is off.
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '2' })"));
    SPAWN_KITTY("ws_aspect_b");

    {
        auto str = getFromSocket("/activewindow");
        EXPECT_CONTAINS(str, "class: ws_aspect_b");
        EXPECT_CONTAINS(str, "size: 1876,1036");
    }

    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '1' })"));

    {
        auto str = getFromSocket("/activewindow");
        EXPECT_CONTAINS(str, "class: ws_aspect_a");
        EXPECT_CONTAINS(str, "size: 1036,1036");
    }

    // The workspace rule can override the tolerance too, and adding it keeps the ratio.
    OK(getFromSocket("/eval hl.workspace_rule({ workspace = '1', single_window_aspect_ratio_tolerance = 0.9 })"));

    {
        auto str = getFromSocket("/activewindow");
        EXPECT_CONTAINS(str, "class: ws_aspect_a");
        EXPECT_CONTAINS(str, "size: 1876,1036");
    }

    OK(getFromSocket("/eval hl.workspace_rule({ workspace = '1', single_window_aspect_ratio_tolerance = 0.1 })"));

    {
        auto str = getFromSocket("/activewindow");
        EXPECT_CONTAINS(str, "class: ws_aspect_a");
        EXPECT_CONTAINS(str, "size: 1036,1036");
    }

    // The workspace rule overrides the global option both ways: 0 0 turns it off here even when the global has it on.
    OK(getFromSocket("/eval hl.workspace_rule({ workspace = '1', single_window_aspect_ratio = '0 0' })"));
    OK(getFromSocket("/eval hl.config({ layout = { single_window_aspect_ratio = '1 1' } })"));

    {
        auto str = getFromSocket("/activewindow");
        EXPECT_CONTAINS(str, "class: ws_aspect_a");
        EXPECT_CONTAINS(str, "size: 1876,1036");
    }

    // The other workspace, without the rule, now follows the global option.
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '2' })"));

    {
        auto str = getFromSocket("/activewindow");
        EXPECT_CONTAINS(str, "class: ws_aspect_b");
        EXPECT_CONTAINS(str, "size: 1036,1036");
    }
}

// Don't crash when focus after global geometry changes
TEST_CASE(crashOnGeomUpdate) {
    SPAWN_KITTY("a");
    SPAWN_KITTY("a");
    SPAWN_KITTY("a");

    // move the layout
    OK(getFromSocket("/eval hl.monitor({ output = 'HEADLESS-2', mode = '1920x1080@60', position = '1000x0', scale = '1' })"));

    // shouldnt crash
    OK(getFromSocket("/dispatch hl.dsp.focus({ direction = 'right' })"));

    // restore HEADLESS-2 position so subsequent tests don't inherit the relocated monitor
    OK(getFromSocket("/eval hl.monitor({ output = 'HEADLESS-2', mode = '1920x1080@60', position = '0x0', scale = '1' })"));
}

// Don't crash when a pending layout refresh runs after monitor teardown.
TEST_CASE(layoutRefreshDuringMonitorTeardown) {
    static constexpr const char* TEST_OUTPUT = "HEADLESS-5";

    getFromSocket(std::format("/output remove {}", TEST_OUTPUT));
    OK(getFromSocket(std::format("/output create headless {}", TEST_OUTPUT)));
    ASSERT(waitForMonitor(TEST_OUTPUT), true);

    CScopeGuard guard = {[&]() {
        Tests::killAllWindows();
        OK(getFromSocket(std::format("/eval hl.monitor({{ output = '{}', disabled = false, mode = '1920x1080@60', position = '1920x0', scale = '1' }})", TEST_OUTPUT)));
        ASSERT(waitForMonitor(TEST_OUTPUT), true);
        OK(getFromSocket(std::format("/output remove {}", TEST_OUTPUT)));
        ASSERT(waitForMonitorRemoved(TEST_OUTPUT), true);
        OK(getFromSocket("/reload"));
    }};

    OK(getFromSocket("/eval hl.monitor({ output = 'HEADLESS-2', mode = '1920x1080@60', position = '0x0', scale = '1' })"));
    OK(getFromSocket(std::format("/eval hl.monitor({{ output = '{}', disabled = false, mode = '1920x1080@60', position = '1920x0', scale = '1' }})", TEST_OUTPUT)));
    ASSERT(waitForMonitor(TEST_OUTPUT), true);

    OK(getFromSocket(std::format("/dispatch hl.dsp.focus({{ monitor = '{}' }})", TEST_OUTPUT)));
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '30' })"));
    SPAWN_KITTY("layout_teardown_a");
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '31' })"));
    SPAWN_KITTY("layout_teardown_b");

    OK(getFromSocket("/dispatch hl.dsp.focus({ monitor = 'HEADLESS-2' })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '1' })"));

    OK(getFromSocket(std::format("/eval hl.monitor({{ output = '{}', disabled = true }}); hl.config({{ general = {{ layout = 'master' }} }})", TEST_OUTPUT)));

    std::this_thread::sleep_for(std::chrono::milliseconds(500));

    ASSERT_CONTAINS(getFromSocket("/version"), "Hyprland");
    EXPECT_CONTAINS(getFromSocket("/monitors all"), TEST_OUTPUT);
}

// Test if size + pos is preserved after fs cycle
TEST_CASE(posPreserve) {
    SPAWN_KITTY("kitty");

    OK(getFromSocket("/dispatch hl.dsp.window.float({ action = 'set', window = 'class:kitty' })"));
    OK(getFromSocket("/dispatch hl.dsp.window.resize({ x = 1337, y = 69, window = 'class:kitty' })"));
    OK(getFromSocket("/dispatch hl.dsp.window.move({ x = 420, y = 420, window = 'class:kitty' })"));

    {
        auto str = getFromSocket("/activewindow");
        EXPECT_CONTAINS(str, "at: 420,420");
        EXPECT_CONTAINS(str, "size: 1337,69");
    }

    OK(getFromSocket("/dispatch hl.dsp.window.fullscreen()"));
    OK(getFromSocket("/dispatch hl.dsp.window.fullscreen()"));

    {
        auto str = getFromSocket("/activewindow");
        EXPECT_CONTAINS(str, "size: 1337,69");
    }

    OK(getFromSocket("/dispatch hl.dsp.window.move({ direction = 'right' })"));

    {
        auto str = getFromSocket("/activewindow");
        EXPECT_CONTAINS(str, "at: 581,420");
        EXPECT_CONTAINS(str, "size: 1337,69");
    }

    OK(getFromSocket("/dispatch hl.dsp.window.fullscreen()"));
    OK(getFromSocket("/dispatch hl.dsp.window.fullscreen()"));

    {
        auto str = getFromSocket("/activewindow");
        EXPECT_CONTAINS(str, "at: 581,420");
        EXPECT_CONTAINS(str, "size: 1337,69");
    }

    OK(getFromSocket("/eval hl.config({ binds = { allow_pin_fullscreen = true } })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '1' })"));
    OK(getFromSocket("/dispatch hl.dsp.window.pin({ action = 'set', window = 'class:kitty' })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '2' })"));
    OK(getFromSocket("/dispatch hl.dsp.window.fullscreen()"));
    OK(getFromSocket("/dispatch hl.dsp.window.fullscreen()"));

    {
        auto str = getFromSocket("/activewindow");
        EXPECT_CONTAINS(str, "at: 581,420");
        EXPECT_CONTAINS(str, "size: 1337,69");
    }
}

TEST_CASE(focusMRUAfterClose) {
    NLog::log("{}Testing focus after close (MRU order)", Colors::GREEN);

    OK(getFromSocket("/reload"));
    OK(getFromSocket("/eval hl.config({ dwindle = { default_split_ratio = 1.25 } })"));
    OK(getFromSocket("/eval hl.config({ input = { focus_on_close = 2 } })"));

    SPAWN_KITTY("kitty_A");
    SPAWN_KITTY("kitty_B");
    SPAWN_KITTY("kitty_C");

    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:kitty_A' })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:kitty_B' })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:kitty_C' })"));

    OK(getFromSocket("/dispatch hl.dsp.window.kill()"));
    Tests::waitUntilWindowsN(2);

    {
        auto str = getFromSocket("/activewindow");
        EXPECT(str.contains("class: kitty_B"), true);
    }

    OK(getFromSocket("/dispatch hl.dsp.window.kill()"));
    Tests::waitUntilWindowsN(1);

    {
        auto str = getFromSocket("/activewindow");
        EXPECT(str.contains("class: kitty_A"), true);
    }
}

TEST_CASE(focusFloatingAfterCloseFloating) {
    NLog::log("{}Testing focus after closing floating window (MRU order)", Colors::GREEN);

    OK(getFromSocket("/reload"));
    OK(getFromSocket("/eval hl.config({ dwindle = { default_split_ratio = 1.25 } })"));

    SPAWN_KITTY("kitty_A");
    SPAWN_KITTY("kitty_B");
    SPAWN_KITTY("kitty_C");

    // Float B and C
    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:kitty_B' })"));
    OK(getFromSocket("/dispatch hl.dsp.window.float({ action = 'toggle' })"));

    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:kitty_C' })"));
    OK(getFromSocket("/dispatch hl.dsp.window.float({ action = 'toggle' })"));

    // Ensure focus order: A (tiled), then B (floating), then C (floating)
    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:kitty_A' })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:kitty_B' })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:kitty_C' })"));

    // Kill C: focus should return to B (floating), not A (tiled)
    OK(getFromSocket("/dispatch hl.dsp.window.kill()"));
    Tests::waitUntilWindowsN(2);

    {
        auto str = getFromSocket("/activewindow");
        EXPECT(str.contains("class: kitty_B"), true);
    }

    // Kill B: focus should return to A (tiled)
    OK(getFromSocket("/dispatch hl.dsp.window.kill()"));
    Tests::waitUntilWindowsN(1);

    {
        auto str = getFromSocket("/activewindow");
        EXPECT(str.contains("class: kitty_A"), true);
    }
}

TEST_CASE(focusPreservedLayoutChange) {
    OK(getFromSocket("r/eval hl.config({ general = { layout = 'master' } })"));

    SPAWN_KITTY("kitty_A");
    SPAWN_KITTY("kitty_B");
    SPAWN_KITTY("kitty_C");
    SPAWN_KITTY("kitty_D");

    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:kitty_C' })"));

    OK(getFromSocket("r/eval hl.config({ general = { layout = 'monocle' } })"));

    {
        auto str = getFromSocket("/activewindow");
        EXPECT(str.contains("class: kitty_C"), true);
    }
}
