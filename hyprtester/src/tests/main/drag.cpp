#include <chrono>
#include <cmath>
#include <linux/input-event-codes.h>
#include <format>
#include <string>
#include <thread>
#include <utility>

#include <hyprutils/utils/ScopeGuard.hpp>

#include "../../shared.hpp"
#include "../../hyprctlCompat.hpp"
#include "../shared.hpp"
#include "tests.hpp"

/// Parses an "X,Y" attribute (as returned by getAttribute for "at" and "size")
/// into a pair of ints. Returns {0, 0} on a malformed value.
static std::pair<int, int> parseXY(const std::string& value) {
    const auto COMMA = value.find(',');
    if (COMMA == std::string::npos)
        return {0, 0};

    try {
        return {std::stoi(value.substr(0, COMMA)), std::stoi(value.substr(COMMA + 1))};
    } catch (...) { return {0, 0}; }
}

/// Window geometry is subject to rounding, gaps and borders, so positions are
/// compared with a small tolerance.
static bool nearly(int a, int b, int tolerance = 4) {
    return std::abs(a - b) <= tolerance;
}

static std::pair<int, int> activeWindowAt() {
    return parseXY(Tests::getAttribute(getFromSocket("/activewindow"), "at"));
}

static std::pair<int, int> activeWindowSize() {
    return parseXY(Tests::getAttribute(getFromSocket("/activewindow"), "size"));
}

/// Tests that dragging a tiled window with binds:drag_center_window enabled
/// centers the window on the cursor once it becomes floating.
TEST_CASE(dragTiledCentered) {
    OK(getFromSocket("/eval hl.config({ binds = { drag_center_window = true } })"));
    OK(getFromSocket("r/eval hl.unbind('SUPER + mouse:272')"));
    OK(getFromSocket("r/eval hl.bind('mouse:272', hl.dsp.window.drag(), { mouse = true })"));

    SPAWN_KITTY("kitty");
    ASSERT(Tests::windowCount(), 1);
    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:kitty' })"));

    // grab well away from the center, so centering is observable
    const auto [AT_X, AT_Y]     = activeWindowAt();
    const auto [SIZE_X, SIZE_Y] = activeWindowSize();
    const int GRAB_X            = AT_X + (SIZE_X * 3) / 4;
    const int GRAB_Y            = AT_Y + (SIZE_Y * 3) / 4;

    OK(getFromSocket(std::format("/dispatch hl.dsp.cursor.move({{ x = {}, y = {} }})", GRAB_X, GRAB_Y)));
    OK(getFromSocket("/eval hl.plugin.test.click(272, 1)"));
    OK(getFromSocket("/dispatch hl.dsp.cursor.move({ x = 700, y = 500 })"));

    {
        // the grab point is ignored, the floating window is centered on the cursor
        const auto [NEW_X, NEW_Y]           = activeWindowAt();
        const auto [NEW_SIZE_X, NEW_SIZE_Y] = activeWindowSize();

        EXPECT(nearly(NEW_X + NEW_SIZE_X / 2, 700), true);
        EXPECT(nearly(NEW_Y + NEW_SIZE_Y / 2, 500), true);
    }

    OK(getFromSocket("/eval hl.plugin.test.click(272, 0)"));
    OK(getFromSocket("/reload"));
    Tests::killAllWindows();
}

/// Tests that dragging a tiled window with binds:drag_center_window disabled maps
/// the grab point proportionally onto the smaller floating window, instead of
/// centering it.
TEST_CASE(dragTiledProportional) {
    OK(getFromSocket("/eval hl.config({ binds = { drag_center_window = false } })"));
    OK(getFromSocket("r/eval hl.unbind('SUPER + mouse:272')"));
    OK(getFromSocket("r/eval hl.bind('mouse:272', hl.dsp.window.drag(), { mouse = true })"));

    SPAWN_KITTY("kitty");
    ASSERT(Tests::windowCount(), 1);
    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:kitty' })"));

    // grab three quarters across and down the tiled window
    const auto [AT_X, AT_Y]     = activeWindowAt();
    const auto [SIZE_X, SIZE_Y] = activeWindowSize();
    const int GRAB_X            = AT_X + (SIZE_X * 3) / 4;
    const int GRAB_Y            = AT_Y + (SIZE_Y * 3) / 4;

    OK(getFromSocket(std::format("/dispatch hl.dsp.cursor.move({{ x = {}, y = {} }})", GRAB_X, GRAB_Y)));
    OK(getFromSocket("/eval hl.plugin.test.click(272, 1)"));
    OK(getFromSocket("/dispatch hl.dsp.cursor.move({ x = 700, y = 500 })"));

    {
        // the window shrinks as it becomes floating, but the cursor should still
        // sit three quarters across and down
        const auto [NEW_X, NEW_Y]           = activeWindowAt();
        const auto [NEW_SIZE_X, NEW_SIZE_Y] = activeWindowSize();

        EXPECT(nearly(NEW_X + (NEW_SIZE_X * 3) / 4, 700), true);
        EXPECT(nearly(NEW_Y + (NEW_SIZE_Y * 3) / 4, 500), true);
    }

    OK(getFromSocket("/eval hl.plugin.test.click(272, 0)"));
    OK(getFromSocket("/reload"));
    Tests::killAllWindows();
}

/// Tests that dragging a fullscreen window with binds:drag_center_window enabled
/// centers it on the cursor once it is restored to its floating size.
TEST_CASE(dragFullscreenCentered) {
    OK(getFromSocket("/eval hl.config({ binds = { drag_center_window = true } })"));
    OK(getFromSocket("r/eval hl.unbind('SUPER + mouse:272')"));
    OK(getFromSocket("r/eval hl.bind('mouse:272', hl.dsp.window.drag(), { mouse = true })"));

    SPAWN_KITTY("kitty");
    ASSERT(Tests::windowCount(), 1);
    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:kitty' })"));
    OK(getFromSocket("/dispatch hl.dsp.window.float({ action = 'set' })"));
    OK(getFromSocket("/dispatch hl.dsp.window.resize({ x = 600, y = 400, window = 'class:kitty' })"));
    OK(getFromSocket("/dispatch hl.dsp.window.move({ x = 100, y = 100, window = 'class:kitty' })"));
    OK(getFromSocket("/dispatch hl.dsp.window.fullscreen({ mode = 'fullscreen', action = 'set' })"));

    // grab well away from the center, so centering is observable
    const auto [AT_X, AT_Y]     = activeWindowAt();
    const auto [SIZE_X, SIZE_Y] = activeWindowSize();
    const int GRAB_X            = AT_X + (SIZE_X * 3) / 4;
    const int GRAB_Y            = AT_Y + (SIZE_Y * 3) / 4;

    OK(getFromSocket(std::format("/dispatch hl.dsp.cursor.move({{ x = {}, y = {} }})", GRAB_X, GRAB_Y)));
    OK(getFromSocket("/eval hl.plugin.test.click(272, 1)"));
    OK(getFromSocket("/dispatch hl.dsp.cursor.move({ x = 700, y = 500 })"));

    {
        // the grab point is ignored, the restored window is centered on the cursor
        const auto [NEW_X, NEW_Y]           = activeWindowAt();
        const auto [NEW_SIZE_X, NEW_SIZE_Y] = activeWindowSize();

        EXPECT_CONTAINS(getFromSocket("/activewindow"), "fullscreen: 0");
        EXPECT(nearly(NEW_X + NEW_SIZE_X / 2, 700), true);
        EXPECT(nearly(NEW_Y + NEW_SIZE_Y / 2, 500), true);
    }

    OK(getFromSocket("/eval hl.plugin.test.click(272, 0)"));
    OK(getFromSocket("/reload"));
    Tests::killAllWindows();
}

/// Tests that dragging a fullscreen window with binds:drag_center_window disabled
/// maps the grab point proportionally onto the restored floating window.
TEST_CASE(dragFullscreenProportional) {
    OK(getFromSocket("/eval hl.config({ binds = { drag_center_window = false } })"));
    OK(getFromSocket("r/eval hl.unbind('SUPER + mouse:272')"));
    OK(getFromSocket("r/eval hl.bind('mouse:272', hl.dsp.window.drag(), { mouse = true })"));

    SPAWN_KITTY("kitty");
    ASSERT(Tests::windowCount(), 1);
    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:kitty' })"));
    OK(getFromSocket("/dispatch hl.dsp.window.float({ action = 'set' })"));
    OK(getFromSocket("/dispatch hl.dsp.window.resize({ x = 600, y = 400, window = 'class:kitty' })"));
    OK(getFromSocket("/dispatch hl.dsp.window.move({ x = 100, y = 100, window = 'class:kitty' })"));
    OK(getFromSocket("/dispatch hl.dsp.window.fullscreen({ mode = 'fullscreen', action = 'set' })"));

    // grab three quarters across and down the fullscreen surface, far away from
    // where the restored floating window would otherwise end up
    const auto [AT_X, AT_Y]     = activeWindowAt();
    const auto [SIZE_X, SIZE_Y] = activeWindowSize();
    const int GRAB_X            = AT_X + (SIZE_X * 3) / 4;
    const int GRAB_Y            = AT_Y + (SIZE_Y * 3) / 4;

    OK(getFromSocket(std::format("/dispatch hl.dsp.cursor.move({{ x = {}, y = {} }})", GRAB_X, GRAB_Y)));
    OK(getFromSocket("/eval hl.plugin.test.click(272, 1)"));
    OK(getFromSocket("/dispatch hl.dsp.cursor.move({ x = 700, y = 500 })"));

    {
        // the window shrinks back to its floating size, but the cursor should still
        // sit three quarters across and down
        const auto [NEW_X, NEW_Y]           = activeWindowAt();
        const auto [NEW_SIZE_X, NEW_SIZE_Y] = activeWindowSize();

        EXPECT_CONTAINS(getFromSocket("/activewindow"), "fullscreen: 0");
        EXPECT(nearly(NEW_X + (NEW_SIZE_X * 3) / 4, 700, 8), true);
        EXPECT(nearly(NEW_Y + (NEW_SIZE_Y * 3) / 4, 500, 8), true);
    }

    OK(getFromSocket("/eval hl.plugin.test.click(272, 0)"));
    OK(getFromSocket("/reload"));
    Tests::killAllWindows();
}

static bool waitForMonitorListed(const char* name, bool listed) {
    for (int i = 0; i < 50; ++i) {
        if (getFromSocket("/monitors").contains(name) == listed)
            return true;

        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    return false;
}

SUBTEST(dragActiveWindow, int fromX, int fromY, int toX, int toY) {
    OK(getFromSocket(std::format("/dispatch hl.dsp.cursor.move({{ x = {}, y = {} }})", fromX, fromY)));
    OK(getFromSocket("/eval hl.plugin.test.click(272, 1)"));
    OK(getFromSocket(std::format("/dispatch hl.dsp.cursor.move({{ x = {}, y = {} }})", toX, toY)));
    OK(getFromSocket("/eval hl.plugin.test.click(272, 0)"));
}

/// Tests that a dragged window moves to the monitor under the cursor, even if
/// most of it is still on the previous monitor.
TEST_CASE(dragAcrossMonitorsFollowsCursor) {
    static constexpr const char*  SECOND_MONITOR = "HEADLESS-3";

    Hyprutils::Utils::CScopeGuard guard = {[&]() {
        Tests::killAllWindows();
        if (getFromSocket("/monitors all").contains(SECOND_MONITOR))
            getFromSocket(std::format("/output remove {}", SECOND_MONITOR));
        getFromSocket("/reload");
    }};

    OK(getFromSocket("/eval hl.monitor({ output = 'HEADLESS-2', mode = '1920x1080@60', position = '0x0', scale = '1' })"));
    OK(getFromSocket(std::format("/eval hl.monitor({{ output = '{}', mode = '1920x1080@60', position = '1920x0', scale = '1' }})", SECOND_MONITOR)));
    ASSERT(getFromSocket(std::format("/output create headless {}", SECOND_MONITOR)), "ok");
    ASSERT(waitForMonitorListed(SECOND_MONITOR, true), true);

    OK(getFromSocket("/eval hl.config({ binds = { drag_center_window = false } })"));
    OK(getFromSocket("r/eval hl.unbind('SUPER + mouse:272')"));
    OK(getFromSocket("r/eval hl.bind('mouse:272', hl.dsp.window.drag(), { mouse = true })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ monitor = 'HEADLESS-2' })"));

    SPAWN_KITTY("kitty");
    ASSERT(Tests::windowCount(), 1);
    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:kitty' })"));

    // tiled: grab near the right edge, so the window's middle stays behind on HEADLESS-2
    {
        const auto [AT_X, AT_Y]     = activeWindowAt();
        const auto [SIZE_X, SIZE_Y] = activeWindowSize();

        CALL_SUBTEST(dragActiveWindow, AT_X + (SIZE_X * 9) / 10, AT_Y + SIZE_Y / 2, 2000, 500);

        EXPECT(getFromSocket(std::format("/repl hl.get_active_window().monitor == hl.get_monitor('{}')", SECOND_MONITOR)), "true");
    }

    // floating: same, back onto HEADLESS-2
    OK(getFromSocket("/dispatch hl.dsp.window.float({ action = 'set', window = 'class:kitty' })"));
    OK(getFromSocket("/dispatch hl.dsp.window.resize({ x = 1000, y = 400, window = 'class:kitty' })"));
    OK(getFromSocket("/dispatch hl.dsp.window.move({ x = 2500, y = 300, window = 'class:kitty' })"));
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    CALL_SUBTEST(dragActiveWindow, 2550, 500, 1800, 500);

    EXPECT(getFromSocket("/repl hl.get_active_window().monitor == hl.get_monitor('HEADLESS-2')"), "true");
}

TEST_CASE(dragLifecycleSignals) {
    OK(getFromSocket("/eval hl.config({ binds = { drag_threshold = 0 } })"));
    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = '5301' })"));
    SPAWN_KITTY("drag_lifecycle");
    OK(getFromSocket("/dispatch hl.dsp.window.float({ action = 'set', window = 'class:drag_lifecycle' })"));
    OK(getFromSocket("/dispatch hl.dsp.window.resize({ x = 300, y = 200, window = 'class:drag_lifecycle' })"));
    OK(getFromSocket("/dispatch hl.dsp.window.move({ x = 200, y = 200, window = 'class:drag_lifecycle' })"));

    OK(getFromSocket("/eval hl.plugin.test.test_drag_lifecycle('drag_lifecycle')"));

    Tests::killAllWindows();
    OK(getFromSocket("/reload"));
}

TEST_CASE(dragModifierRelease) {
    SPAWN_KITTY("drag_modifier");
    ASSERT(Tests::windowCount(), 1);
    OK(getFromSocket("/dispatch hl.dsp.window.float({ action = 'set' })"));
    Hyprutils::Utils::CScopeGuard cleanup([] {
        Tests::killAllWindows();
        getFromSocket("/reload");
    });
    OK(getFromSocket("/eval hl.config({ general = { snap = { enabled = false } }, binds = { drag_threshold = 0 } }); "
                     "hl.bind('SUPER + SHIFT + mouse:272', hl.dsp.window.drag(), { mouse = true })"));
    OK(getFromSocket("/dispatch hl.dsp.window.resize({ x = 400, y = 300 })"));
    OK(getFromSocket("/dispatch hl.dsp.window.move({ x = 200, y = 200 })"));
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    // Physical keyboards send the key event before publishing the new modifier mask.
    constexpr int META = 1 << 6, SHIFT = 1;
    const auto    key = [](int code, bool pressed, int before, int after) {
        return getFromSocket(std::format("/eval hl.plugin.test.keybind_modmask({}, {}, {}); hl.plugin.test.set_mods(0, {}, 0, 0, 0)", pressed ? 1 : 0, before, code + 8, after));
    };
    for (const bool KEEP : {false, true}) {
        if (KEEP)
            OK(getFromSocket("/eval hl.config({ binds = { end_drag_on_mod_release = false } })"));

        for (const auto& [BUTTON, EXTRA] : {std::pair{BTN_LEFT, 0}, std::pair{BTN_RIGHT, 0}, std::pair{BTN_LEFT, SHIFT}}) {
            const auto [X, Y] = activeWindowAt();
            const auto [W, H] = activeWindowSize();
            const auto GRAB_X = X + W * 3 / 4;
            const auto GRAB_Y = Y + H * 3 / 4;
            OK(getFromSocket(std::format("/dispatch hl.dsp.cursor.move({{ x = {}, y = {} }})", GRAB_X, GRAB_Y)));
            OK(key(KEY_LEFTMETA, true, 0, META));
            if (EXTRA)
                OK(key(KEY_LEFTSHIFT, true, META, META | SHIFT));
            OK(getFromSocket(std::format("/eval hl.plugin.test.click({}, 1)", BUTTON)));
            EXPECT_OK(getFromSocket("/eval hl.plugin.test.expect_drag_state(true, true)"));
            EXPECT_OK(key(KEY_LEFTMETA, false, META | EXTRA, EXTRA));
            if (EXTRA)
                EXPECT_OK(key(KEY_LEFTSHIFT, false, SHIFT, 0));
            EXPECT_OK(getFromSocket(std::format("/eval hl.plugin.test.expect_drag_state({}, {})", KEEP, KEEP)));
            // Resize motion is throttled to the monitor refresh rate, even across consecutive drags.
            if (BUTTON == BTN_RIGHT)
                std::this_thread::sleep_for(std::chrono::milliseconds(25));
            EXPECT_OK(getFromSocket(std::format("/dispatch hl.dsp.cursor.move({{ x = {}, y = {} }})", GRAB_X + 40, GRAB_Y)));
            EXPECT_OK(getFromSocket(std::format("/eval hl.plugin.test.click({}, 0)", BUTTON)));
            EXPECT_OK(getFromSocket("/eval hl.plugin.test.expect_drag_state(false, false)"));
            EXPECT(nearly(activeWindowAt().first, X + (KEEP && BUTTON == BTN_LEFT ? 40 : 0)), true);
            EXPECT(nearly(activeWindowSize().first, W + (KEEP && BUTTON == BTN_RIGHT ? 40 : 0)), true);
        }
    }

    // Releasing a non-modifier must still end the drag while Super and the button are held.
    OK(key(KEY_A, true, 0, 0));
    OK(key(KEY_LEFTMETA, true, 0, META));
    OK(getFromSocket("/eval hl.plugin.test.click(272, 1)"));
    EXPECT_OK(getFromSocket("/eval hl.plugin.test.expect_drag_state(true, true)"));
    EXPECT_OK(key(KEY_A, false, META, META));
    EXPECT_OK(getFromSocket("/eval hl.plugin.test.expect_drag_state(false, false)"));
    EXPECT_OK(getFromSocket("/eval hl.plugin.test.click(272, 0)"));
    EXPECT_OK(key(KEY_LEFTMETA, false, META, 0));

    // The same key acts as Caps Lock in US and Eisu_toggle in Japanese. Its action is selected on press.
    OK(getFromSocket("r/eval hl.config({ input = { kb_layout = 'us,jp', kb_options = '' }, binds = { end_drag_on_mod_release = false } })"));
    constexpr int US = 0, JP = 1;
    for (const auto& [PRESS_GROUP, RELEASE_GROUP] : {std::pair{JP, JP}, std::pair{JP, US}, std::pair{US, JP}}) {
        OK(getFromSocket(std::format("/eval hl.plugin.test.set_mods(0, 0, 0, 0, {}); hl.plugin.test.keybind(1, 0, {})", PRESS_GROUP, KEY_CAPSLOCK + 8)));
        OK(getFromSocket(std::format("/eval hl.plugin.test.keybind(1, 0, {}); hl.plugin.test.set_mods(0, {}, 0, 0, {})", KEY_LEFTMETA + 8, META, PRESS_GROUP)));
        OK(getFromSocket("/eval hl.plugin.test.click(272, 1)"));
        EXPECT_OK(getFromSocket("/eval hl.plugin.test.expect_drag_state(true, true)"));
        EXPECT_OK(getFromSocket(std::format("/eval hl.plugin.test.set_mods(0, {}, 0, 0, {}); hl.plugin.test.keybind(0, 7, {})", META, RELEASE_GROUP, KEY_CAPSLOCK + 8)));
        EXPECT_OK(getFromSocket(std::format("/eval hl.plugin.test.expect_drag_state({}, {})", PRESS_GROUP == US, PRESS_GROUP == US)));
        EXPECT_OK(getFromSocket("/eval hl.plugin.test.click(272, 0)"));
        EXPECT_OK(key(KEY_LEFTMETA, false, META, 0));
    }
}

TEST_CASE(dragThresholdSurvivesScrollEvents) {
    OK(getFromSocket("/eval hl.config({ general = { snap = { enabled = false } } })"));
    OK(getFromSocket("/eval hl.config({ binds = { scroll_event_delay = 0 } })"));
    OK(getFromSocket("/eval hl.unbind('SUPER + mouse:272'); hl.bind('mouse:272', hl.dsp.window.drag(), { mouse = true })"));
    SPAWN_KITTY("drag_threshold");
    ASSERT(Tests::windowCount(), 1);
    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:drag_threshold' })"));
    OK(getFromSocket("/dispatch hl.dsp.window.float({ action = 'set' })"));
    OK(getFromSocket("/dispatch hl.dsp.window.resize({ x = 300, y = 200, window = 'class:drag_threshold' })"));

    for (const int THRESHOLD : {0, 40}) {
        OK(getFromSocket(std::format("/eval hl.config({{ binds = {{ drag_threshold = {} }} }})", THRESHOLD)));
        OK(getFromSocket("/dispatch hl.dsp.window.move({ x = 200, y = 200, window = 'class:drag_threshold' })"));
        // Let the client configure and animated geometry settle before the hit-tested grab.
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        OK(getFromSocket("/dispatch hl.dsp.cursor.move({ x = 350, y = 300 })"));
        bool                          buttonHeld = true;
        Hyprutils::Utils::CScopeGuard releaseButton([&] {
            if (buttonHeld)
                getFromSocket("/eval hl.plugin.test.click(272, 0)");
        });
        OK(getFromSocket("/eval hl.plugin.test.click(272, 1)"));
        EXPECT_OK(getFromSocket(std::format("/eval hl.plugin.test.expect_drag_state(true, {})", THRESHOLD == 0)));

        if (THRESHOLD > 0) {
            // Motion below the threshold must not pick up the window.
            OK(getFromSocket("/dispatch hl.dsp.cursor.move({ x = 360, y = 300 })"));
            EXPECT_OK(getFromSocket("/eval hl.plugin.test.expect_drag_state(true, false)"));
            EXPECT(nearly(activeWindowAt().first, 200), true);
        }

        OK(getFromSocket("/dispatch hl.dsp.cursor.move({ x = 410, y = 300 })"));
        EXPECT_OK(getFromSocket("/eval hl.plugin.test.expect_drag_state(true, true)"));
        const auto [BEFORE_X, BEFORE_Y] = activeWindowAt();

        // Scroll events run processEvent without ending the mouse drag.
        OK(getFromSocket("/eval hl.plugin.test.scroll(120)"));
        EXPECT_OK(getFromSocket("/eval hl.plugin.test.expect_drag_state(true, true)"));
        OK(getFromSocket("/eval hl.plugin.test.scroll(-120)"));
        EXPECT_OK(getFromSocket("/eval hl.plugin.test.expect_drag_state(true, true)"));

        // A small move must follow immediately, without requiring the threshold again.
        OK(getFromSocket("/dispatch hl.dsp.cursor.move({ x = 420, y = 300 })"));
        const auto [AFTER_X, AFTER_Y] = activeWindowAt();
        EXPECT(nearly(AFTER_X, BEFORE_X + 10), true);
        EXPECT(nearly(AFTER_Y, BEFORE_Y), true);

        OK(getFromSocket("/eval hl.plugin.test.click(272, 0)"));
        buttonHeld = false;
        EXPECT_OK(getFromSocket("/eval hl.plugin.test.expect_drag_state(false, false)"));

        // A new drag starts with its own threshold, not the previous drag's latch.
        buttonHeld = true;
        OK(getFromSocket("/eval hl.plugin.test.click(272, 1)"));
        EXPECT_OK(getFromSocket(std::format("/eval hl.plugin.test.expect_drag_state(true, {})", THRESHOLD == 0)));
        OK(getFromSocket("/eval hl.plugin.test.click(272, 0)"));
        buttonHeld = false;
        EXPECT_OK(getFromSocket("/eval hl.plugin.test.expect_drag_state(false, false)"));
    }

    Tests::killAllWindows();
    OK(getFromSocket("/reload"));
}
