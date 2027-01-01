#include "tests.hpp"
#include "../../shared.hpp"
#include "../../hyprctlCompat.hpp"
#include <chrono>
#include <format>
#include <thread>
#include <unistd.h>
#include <hyprutils/os/Process.hpp>
#include <hyprutils/memory/WeakPtr.hpp>
#include "../shared.hpp"

using namespace Hyprutils::OS;
using namespace Hyprutils::Memory;

#define UP CUniquePointer
#define SP CSharedPointer

const static auto SLEEP_DURATIONS = std::array{1, 10};

TEST_CASE(processSpawning) {
    for (const auto duration : SLEEP_DURATIONS) {
        // Note: POSIX sleep does not support fractional seconds, so
        // can't sleep for less than 1 second.
        OK(getFromSocket(std::format("/dispatch hl.dsp.exec_cmd('sleep {}')", duration)));

        // Ensure that sleep is our child
        const std::string sleepPidS = Tests::execAndGet("pgrep sleep");
        pid_t             sleepPid;
        try {
            sleepPid = std::stoull(sleepPidS);
        } catch (...) { FAIL_TEST("Sleep was not spawned or several sleeps are running: pgrep returned '{}'", sleepPidS); }

        const std::string sleepParentComm = Tests::execAndGet(std::format("cat \"/proc/$(ps -o ppid:1= -p {})/comm\"", sleepPidS));
        NLog::log("{}Expecting that sleep's parent is Hyprland", Colors::YELLOW);
        EXPECT_CONTAINS(sleepParentComm, "Hyprland");

        std::this_thread::sleep_for(std::chrono::seconds(duration));

        // Ensure that sleep did not become a zombie
        EXPECT(Tests::processAlive(sleepPid), false);
    }
}

TEST_CASE(luaProcessSpawning) {
    // Can't do anything longer than a 5-second sleep, the socket times out
    const auto DURATION = 1;

    const auto COMMAND = std::format("/repl os.execute('sleep {}')", DURATION);

    // Custom socket stuff, mostly copied from getFromSocket().
    // We need this so we can check ps while the command is running (and HL is
    // blocked), before the socket response comes back
    const auto SERVERSOCKET = connectSocket();
    ASSERT(SERVERSOCKET < 0, false);
    const auto SUCCESS = sendSocketCommand(COMMAND, SERVERSOCKET);
    ASSERT(SUCCESS, true);

    // Do stuff here, before we try to read the response

    // Ensure that sleep is our child
    const std::string sleepPidS = Tests::execAndGet("pgrep sleep");
    pid_t             sleepPid;
    try {
        sleepPid = std::stoull(sleepPidS);
    } catch (...) { FAIL_TEST("Sleep was not spawned or several sleeps are running: pgrep returned '{}'", sleepPidS); }

    const std::string sleepParentComm = Tests::execAndGet(std::format("cat \"/proc/$(ps -o ppid:1= -p {})/comm\"", sleepPidS));
    NLog::log("{}Expecting that sleep's parent is Hyprland", Colors::YELLOW);
    EXPECT_CONTAINS(sleepParentComm, "Hyprland");

    // Now read
    const auto reply = getSocketResponse(SERVERSOCKET);
    close(SERVERSOCKET);
    // End custom socket stuff

    ASSERT(reply, "true\texit\t0");

    // Ensure that sleep did not become a zombie
    EXPECT(Tests::processAlive(sleepPid), false);
}
