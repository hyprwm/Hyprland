#include "shared.hpp"
#include <cassert>
#include <csignal>
#include <cerrno>
#include <thread>
#include <print>
#include <fstream>
#include <format>
#include "../shared.hpp"
#include "../hyprctlCompat.hpp"

using namespace Hyprutils::OS;
using namespace Hyprutils::Memory;

// TODO: when run locally, the user's default shell affects the behavior of kitty.
//       For instance, the `fish` shell will change the window name shortly after a window is open.
//       Should we always launch kitty with `sh` by default?
CUniquePointer<CProcess> Tests::spawnKitty(const std::string& class_, const std::vector<std::string> args) {
    const auto               COUNT_BEFORE = windowCount();

    std::vector<std::string> programArgs = args;
    if (!class_.empty()) {
        programArgs.insert(programArgs.begin(), "--class");
        programArgs.insert(programArgs.begin() + 1, class_);
    }
    CUniquePointer<CProcess> kitty = makeUnique<CProcess>("kitty", programArgs);
    kitty->addEnv("WAYLAND_DISPLAY", WLDISPLAY);
    kitty->runAsync();

    std::this_thread::sleep_for(std::chrono::milliseconds(10));

    // wait while kitty spawns
    int counter = 0;
    while (processAlive(kitty->pid()) && windowCount() == COUNT_BEFORE) {
        counter++;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));

        if (counter > 50)
            return nullptr;
    }

    if (!processAlive(kitty->pid()))
        return nullptr;

    // let the map-time xdg state round-trip settle before a test mutates the window
    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    return kitty;
}

CUniquePointer<CProcess> Tests::spawnLayerKitty(const std::string& namespace_, const std::vector<std::string> args) {
    std::vector<std::string> programArgs = args;
    if (!namespace_.empty()) {
        programArgs.insert(programArgs.begin(), "--class");
        programArgs.insert(programArgs.begin() + 1, namespace_);
    }

    programArgs.insert(programArgs.begin(), "+kitten");
    programArgs.insert(programArgs.begin() + 1, "panel");

    CUniquePointer<CProcess> kitty = makeUnique<CProcess>("kitty", programArgs);
    kitty->addEnv("WAYLAND_DISPLAY", WLDISPLAY);
    kitty->runAsync();

    std::this_thread::sleep_for(std::chrono::milliseconds(10));

    // wait while the layer spawns
    int counter = 0;
    while (processAlive(kitty->pid()) && countOccurrences(getFromSocket("/layers"), std::format("pid: {}", kitty->pid())) == 0) {
        counter++;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));

        if (counter > 50)
            return nullptr;
    }

    if (!processAlive(kitty->pid()))
        return nullptr;

    return kitty;
}

bool Tests::processAlive(pid_t pid) {
    errno   = 0;
    int ret = kill(pid, 0);
    return ret != -1 || errno != ESRCH;
}

int Tests::windowCount() {
    return countOccurrences(getFromSocket("/clients"), "focusHistoryID: ");
}

int Tests::countOccurrences(const std::string& in, const std::string& what) {
    int  cnt = 0;
    auto pos = in.find(what);
    while (pos != std::string::npos) {
        cnt++;
        pos = in.find(what, pos + what.length());
    }

    return cnt;
}

void Tests::sync(int rounds) {
    for (int i = 0; i < rounds; ++i)
        getFromSocket("/version");
}

bool Tests::killAllWindows() {
    auto str = getFromSocket("/clients");
    auto pos = str.find("Window ");
    while (pos != std::string::npos) {
        auto pos2 = str.find(" -> ", pos);
        getFromSocket(std::format("/dispatch hl.dsp.window.kill({{ window = 'address:0x{}' }})", str.substr(pos + 7, pos2 - pos - 7)));
        pos = str.find("Window ", pos + 5);
    }

    int counter = 0;
    while (Tests::windowCount() != 0) {
        counter++;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));

        if (counter > 50) {
            std::println("{}Timed out waiting for windows to close", Colors::RED);
            return false;
        }
    }

    return true;
}

void Tests::waitUntilWindowsN(int n) {
    int counter = 0;
    while (Tests::windowCount() != n) {
        counter++;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));

        if (counter > 50) {
            std::println("{}Timed out waiting for windows", Colors::RED);
            return;
        }
    }
}

int Tests::layerCount() {
    return countOccurrences(getFromSocket("/layers"), "namespace: ");
}

bool Tests::killAllLayers() {
    auto str = getFromSocket("/layers");
    auto pos = str.find("pid: ");
    while (pos != std::string::npos) {
        auto pid = stoi(str.substr(pos + 5, str.find('\n', pos)));
        kill(pid, 15);

        // we need to wait for a bit because for some reason otherwise we'll end up
        // with layers with pid -1 if they are all removed at the same time
        std::this_thread::sleep_for(std::chrono::milliseconds(100));

        pos = str.find("pid: ", pos + 5);
    }

    int counter = 0;
    while (Tests::layerCount() != 0) {
        counter++;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));

        if (counter > 50) {
            std::println("{}Timed out waiting for layers to close", Colors::RED);
            return false;
        }
    }

    return true;
}

void Tests::waitUntilLayersN(int n) {

    int counter = 0;
    while (Tests::layerCount() != n) {
        counter++;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));

        if (counter > 50) {
            std::println("{}Timed out waiting for layers", Colors::RED);
            return;
        }
    }
}

std::string Tests::execAndGet(const std::string& cmd) {
    CProcess proc("/bin/sh", {"-c", cmd});

    if (!proc.runSync()) {
        return "error";
    }

    return proc.stdOut();
}

bool Tests::writeFile(const std::string& name, const std::string& contents) {
    std::ofstream of(name, std::ios::trunc);
    if (!of.good())
        return false;

    of << contents;
    of.close();

    return true;
}

std::string Tests::getAttribute(const std::string& hyprlandResponse, std::string attr) {
    attr += ": ";
    auto pos = hyprlandResponse.find(attr);
    if (pos == std::string::npos) {
        NLog::log("{}Window attribute not found: '{}'", Colors::RED, attr);
        return "Wrong window attribute";
    }
    pos += attr.size();
    auto pos2 = hyprlandResponse.find('\n', pos);
    return hyprlandResponse.substr(pos, pos2 - pos);
}

std::string Tests::getWindowID(const std::string& hyprlandActiveWindowResponse) {
    // Depends on the window ID line being formatted like `Window 6205fe70d6e0 -> bash:` -- i.e. 12 char ID after `Window`

    return hyprlandActiveWindowResponse.substr(7, 12);
}

std::string Tests::clientBlockForClass(const std::string& className) {
    const auto clients  = getFromSocket("/clients");
    const auto classPos = clients.find(std::format("class: {}", className));
    if (classPos == std::string::npos)
        return "";

    auto blockStart = clients.rfind("Window ", classPos);
    if (blockStart == std::string::npos)
        blockStart = 0;

    auto blockEnd = clients.find("\n\n", classPos);
    if (blockEnd == std::string::npos)
        blockEnd = clients.length();

    return clients.substr(blockStart, blockEnd - blockStart);
}
