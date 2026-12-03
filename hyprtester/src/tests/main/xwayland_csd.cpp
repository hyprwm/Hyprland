#include "../../hyprctlCompat.hpp"
#include "../../shared.hpp"
#include "../shared.hpp"
#include "tests.hpp"

#include <chrono>
#include <string>
#include <thread>

#include <hyprutils/utils/ScopeGuard.hpp>

// property changes take a roundtrip through the X server
static bool waitForCSD(bool csd) {
    for (int i = 0; i < 50; ++i) {
        if (Tests::getAttribute(getFromSocket("/clients"), "csd") == (csd ? "1" : "0"))
            return true;

        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    return false;
}

static std::string borderSize() {
    return getFromSocket("/getprop class:XEyes border_size");
}

TEST_CASE(xwaylandMotifHintsDecideCSD) {
    Hyprutils::Utils::CScopeGuard cleanup([] { Tests::killAllWindows(); });

    OK(getFromSocket("/eval hl.config({ general = { border_size = 2 } })"));
    OK(getFromSocket("/eval hl.window_rule({ match = { class = 'XEyes', csd = true }, border_size = 7 })"));

    OK(getFromSocket("/dispatch hl.dsp.exec_cmd('xeyes')"));
    Tests::waitUntilWindowsN(1);
    ASSERT_CONTAINS(getFromSocket("/clients"), "class: XEyes\n");

    // the WM decorates by default
    EXPECT(waitForCSD(false), true);
    EXPECT_CONTAINS(borderSize(), "2");

    OK(getFromSocket("/eval hl.plugin.test.set_motif_hints('XEyes', 2, 0)"));
    EXPECT(waitForCSD(true), true);
    EXPECT_CONTAINS(borderSize(), "7");

    OK(getFromSocket("/eval hl.plugin.test.set_motif_hints('XEyes', 2, 1)"));
    EXPECT(waitForCSD(false), true);
    EXPECT_CONTAINS(borderSize(), "2");

    OK(getFromSocket("/eval hl.plugin.test.set_motif_hints('XEyes', 2, 0)"));
    EXPECT(waitForCSD(true), true);

    // decorations don't count without their flag
    OK(getFromSocket("/eval hl.plugin.test.set_motif_hints('XEyes', 0, 0)"));
    EXPECT(waitForCSD(false), true);

    OK(getFromSocket("/eval hl.plugin.test.set_motif_hints('XEyes', 2, 0)"));
    EXPECT(waitForCSD(true), true);

    OK(getFromSocket("/eval hl.plugin.test.set_motif_hints('XEyes')"));
    EXPECT(waitForCSD(false), true);
    EXPECT_CONTAINS(borderSize(), "2");
}
