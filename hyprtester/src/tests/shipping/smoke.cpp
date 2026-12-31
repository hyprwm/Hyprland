#include <hyprutils/string/String.hpp>

#include "../../shared.hpp"
#include "../../hyprctlCompat.hpp"
#include "../shared.hpp"
#include "tests.hpp"

using namespace Hyprutils::String;

static bool noConfigErrors() {
    return trim(getFromSocket("/configerrors")).empty();
}

TEST_CASE(shippingConfigLoads) {
    EXPECT(noConfigErrors(), true);

    // make sure we're actually on the shipped paths
    EXPECT_CONTAINS(getFromSocket("/getoption animations:enabled"), "bool: true");
    EXPECT_CONTAINS(getFromSocket("/getoption misc:transaction_timeout"), "int: 50");

    OK(getFromSocket("/reload"));
    EXPECT(noConfigErrors(), true);
}

TEST_CASE(shippingWindowLifecycle) {
    SPAWN_KITTY("shipping_a");
    SPAWN_KITTY("shipping_b");
    EXPECT(Tests::windowCount(), 2);

    OK(getFromSocket("/dispatch hl.dsp.window.float({ action = 'toggle' })"));
    EXPECT_CONTAINS(getFromSocket("/activewindow"), "floating: 1");

    OK(getFromSocket("/dispatch hl.dsp.window.float({ action = 'toggle' })"));
    EXPECT_CONTAINS(getFromSocket("/activewindow"), "floating: 0");

    OK(getFromSocket("/dispatch hl.dsp.window.fullscreen()"));
    EXPECT_CONTAINS(getFromSocket("/activewindow"), "fullscreen: 2");

    OK(getFromSocket("/dispatch hl.dsp.window.fullscreen()"));
    EXPECT_CONTAINS(getFromSocket("/activewindow"), "fullscreen: 0");

    OK(getFromSocket("/dispatch hl.dsp.window.move({ workspace = 2 })"));
    EXPECT_CONTAINS(getFromSocket("/activeworkspace"), "workspace 2 (2)");

    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = 1 })"));
    EXPECT_CONTAINS(getFromSocket("/activeworkspace"), "workspace 1 (1)");
    EXPECT(Tests::windowCount(), 2);

    OK(getFromSocket("/dispatch hl.dsp.window.close()"));
    Tests::waitUntilWindowsN(1);

    OK(getFromSocket("/dispatch hl.dsp.focus({ workspace = 2 })"));
    OK(getFromSocket("/dispatch hl.dsp.window.close()"));
    Tests::waitUntilWindowsN(0);
}
