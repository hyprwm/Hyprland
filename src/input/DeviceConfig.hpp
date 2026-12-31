#pragma once

#include "../helpers/memory/Memory.hpp"

#include <string>

class IKeyboard;
class IPointer;
class ITouch;
class CTablet;
class CTabletTool;

// Applies the device config, from the global and per-device options, to input devices.
namespace Input::DeviceConfig {
    // devices without an explicit "enabled" are enabled
    bool deviceEnabled(const std::string& name);

    void applyKeyboard(SP<IKeyboard> pKeyboard);
    // everything but enabling / disabling the pointer itself, which the input manager routes
    void applyPointer(SP<IPointer> pointer);
    void applyTouch(SP<ITouch> touch);
    void applyTablet(SP<CTablet> tablet);
    void applyTabletTool(SP<CTabletTool> tool);
}
