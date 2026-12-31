#include "../../hyprctlCompat.hpp"
#include "../shared.hpp"
#include "build.hpp"
#include "tests.hpp"

#include <chrono>
#include <csignal>
#include <format>
#include <string>
#include <thread>

#include <hyprutils/os/Process.hpp>
#include <hyprutils/utils/ScopeGuard.hpp>

using namespace Hyprutils::OS;
using namespace Hyprutils::Utils;

// Replacing the primary selection while the pointer is over a client without a primary selection
// device must keep the new source and cancel the old one, otherwise its owner leaks (#17217).
TEST_CASE(primarySelectionCancelsReplacedSourceWithoutDevice) {
    CProcess client(std::format("{}/primary-selection", binaryDir), {});
    client.addEnv("WAYLAND_DISPLAY", WLDISPLAY);
    ASSERT(client.runAsync(), true);
    CScopeGuard cleanup([&] {
        if (Tests::processAlive(client.pid()))
            kill(client.pid(), SIGKILL);
    });

    std::string clients;
    for (size_t i = 0; i < 50; ++i) {
        ASSERT(Tests::processAlive(client.pid()), true);
        clients = getFromSocket("/clients");
        if (clients.contains("class: primary-selection") && clients.contains("mapped: 1"))
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    ASSERT_CONTAINS(clients, "class: primary-selection");

    // Move the cursor away and back onto the window, so it is guaranteed to (re)gain pointer focus.
    OK(getFromSocket("/dispatch hl.dsp.focus({ window = 'class:primary-selection' })"));
    OK(getFromSocket("/dispatch hl.dsp.cursor.move({ x = 0, y = 0 })"));
    OK(getFromSocket("/dispatch hl.dsp.cursor.move({ x = 960, y = 540 })"));

    EXPECT_OK(getFromSocket("/eval hl.plugin.test.expect_primary_selection_cancel()"));
}
