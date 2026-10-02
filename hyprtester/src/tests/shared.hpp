#pragma once

#include <hyprutils/os/Process.hpp>
#include <hyprutils/memory/WeakPtr.hpp>
#include <sys/types.h>

//NOLINTNEXTLINE
namespace Tests {
    [[nodiscard("Check whether kitty was spawned successfully or use the SPAWN_KITTY macro")]]
    Hyprutils::Memory::CUniquePointer<Hyprutils::OS::CProcess> spawnKitty(const std::string& class_ = "", const std::vector<std::string> args = {});
    [[nodiscard("Check whether kitty was spawned successfully or use the SPAWN_LAYER_KITTY macro")]]
    Hyprutils::Memory::CUniquePointer<Hyprutils::OS::CProcess> spawnLayerKitty(const std::string& namespace_ = "", const std::vector<std::string> args = {});
    bool                                                       processAlive(pid_t pid);
    int                                                        windowCount();
    int                                                        countOccurrences(const std::string& in, const std::string& what);
    void                                                       sync(int rounds = 3);
    bool                                                       killAllWindows();
    void                                                       waitUntilWindowsN(int n, const std::string& why = "");
    int                                                        layerCount();
    bool                                                       killAllLayers();
    void                                                       waitUntilLayersN(int n);

    std::string                                                execAndGet(const std::string& cmd);
    bool                                                       writeFile(const std::string& name, const std::string& contents);
    /**
     * Extracts the given attribute from Hyprland's response to requests such as `/clients`, `/workspaces`, etc.
     * Automatically appends `: ` to `attr`.
     *
     * For example, `Tests::getAttribute(getFromSocket("/activewindow"), "at")` returns the active window's coordinates, e.g., `"2,32"`
     */
    std::string getAttribute(const std::string& hyprlandResponse, std::string attr);

    /**
    * Extracts window ID from activeWindow output
    */
    std::string getWindowID(const std::string& hyprlandActiveWindowResponse);

    /**
    * Extracts the `/clients` block of the first window with the given class, or an empty string
    */
    std::string clientBlockForClass(const std::string& className);
};
