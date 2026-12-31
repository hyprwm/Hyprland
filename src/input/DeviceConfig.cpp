#include "DeviceConfig.hpp"
#include "../config/ConfigManager.hpp"
#include "../debug/log/Logger.hpp"
#include "../devices/IKeyboard.hpp"
#include "../devices/IPointer.hpp"
#include "../devices/ITouch.hpp"
#include "../devices/Tablet.hpp"
#include "../event/EventBus.hpp"
#include "../ipc/s2/S2.hpp"
#include "../output/Monitor.hpp"
#include "../permissions/DynamicPermissionManager.hpp"
#include "../state/MonitorState.hpp"

#include <aquamarine/input/Input.hpp>
#include <hyprutils/string/VarList.hpp>
#include <hyprutils/string/VarList2.hpp>

using namespace Hyprutils::String;

// The third row is always 0 0 1 and is not expected by `libinput_device_config_calibration_set_matrix`
static constexpr float MATRICES[8][6] = {{// normal
                                          1, 0, 0, 0, 1, 0},
                                         {// rotation 90°
                                          0, -1, 1, 1, 0, 0},
                                         {// rotation 180°
                                          -1, 0, 1, 0, -1, 1},
                                         {// rotation 270°
                                          0, 1, 0, -1, 0, 1},
                                         {// flipped
                                          -1, 0, 1, 0, 1, 0},
                                         {// flipped + rotation 90°
                                          0, 1, 0, 1, 0, 0},
                                         {// flipped + rotation 180°
                                          1, 0, 0, 0, -1, 1},
                                         {// flipped + rotation 270°
                                          0, -1, 1, -1, 0, 1}};

bool                   Input::DeviceConfig::deviceEnabled(const std::string& name) {
    return Config::mgr()->deviceConfigExists(name) && Config::mgr()->deviceConfigExplicitlySet(name, "enabled") ? Config::mgr()->getDeviceInt(name, "enabled") : true;
}

void Input::DeviceConfig::applyKeyboard(SP<IKeyboard> pKeyboard) {
    auto       devname = pKeyboard->m_hlName;

    const auto HASCONFIG = Config::mgr()->deviceConfigExists(devname);

    LOG(Log::DEBUG, "ApplyConfigToKeyboard for \"{}\", hasconfig: {}", devname, sc<int>(HASCONFIG));

    const auto REPEATRATE  = Config::mgr()->getDeviceInt(devname, "repeat_rate", "input:repeat_rate");
    const auto REPEATDELAY = Config::mgr()->getDeviceInt(devname, "repeat_delay", "input:repeat_delay");

    const auto NUMLOCKON         = Config::mgr()->getDeviceInt(devname, "numlock_by_default", "input:numlock_by_default");
    const auto RESOLVEBINDSBYSYM = Config::mgr()->getDeviceInt(devname, "resolve_binds_by_sym", "input:resolve_binds_by_sym");

    const auto FILEPATH = Config::mgr()->getDeviceString(devname, "kb_file", "input:kb_file");
    const auto RULES    = Config::mgr()->getDeviceString(devname, "kb_rules", "input:kb_rules");
    const auto MODEL    = Config::mgr()->getDeviceString(devname, "kb_model", "input:kb_model");
    const auto LAYOUT   = Config::mgr()->getDeviceString(devname, "kb_layout", "input:kb_layout");
    const auto VARIANT  = Config::mgr()->getDeviceString(devname, "kb_variant", "input:kb_variant");
    const auto OPTIONS  = Config::mgr()->getDeviceString(devname, "kb_options", "input:kb_options");

    const auto ENABLED    = deviceEnabled(devname);
    const auto ALLOWBINDS = HASCONFIG && Config::mgr()->deviceConfigExplicitlySet(devname, "keybinds") ? Config::mgr()->getDeviceInt(devname, "keybinds") : true;

    pKeyboard->m_deviceTags.clear();
    for (const auto& tagString : CVarList2(Config::mgr()->getDeviceString(devname, "tags"))) {
        pKeyboard->m_deviceTags.emplace(std::string_view(tagString));
    }

    pKeyboard->m_enabled           = ENABLED;
    pKeyboard->m_resolveBindsBySym = RESOLVEBINDSBYSYM;
    pKeyboard->m_allowBinds        = ALLOWBINDS;

    const auto PERM = Permissions::mgr()->clientPermissionModeWithString(-1, pKeyboard->m_hlName, PERMISSION_TYPE_KEYBOARD);

    if (PERM == PERMISSION_RULE_ALLOW_MODE_PENDING) {

        // disallow while pending
        pKeyboard->m_allowed = false;

        const auto PROMISE = Permissions::mgr()->promiseFor(-1, pKeyboard->m_hlName, PERMISSION_TYPE_KEYBOARD);
        if (!PROMISE)
            LOG(Log::ERR, "BUG THIS: No promise for client permission for keyboard");
        else {
            PROMISE->then([k = WP<IKeyboard>{pKeyboard}](SP<CPromiseResult<eDynamicPermissionAllowMode>> r) {
                if (r->hasError()) {
                    LOG(Log::ERR, "BUG THIS: No permission returned for keyboard");
                    return;
                }

                if (!k)
                    return;

                k->m_allowed = r->result() == PERMISSION_RULE_ALLOW_MODE_ALLOW;
            });
        }
    } else
        pKeyboard->m_allowed = PERM == PERMISSION_RULE_ALLOW_MODE_ALLOW;

    try {
        if (NUMLOCKON == pKeyboard->m_numlockOn && REPEATDELAY == pKeyboard->m_repeatDelay && REPEATRATE == pKeyboard->m_repeatRate && RULES == pKeyboard->m_currentRules.rules &&
            MODEL == pKeyboard->m_currentRules.model && LAYOUT == pKeyboard->m_currentRules.layout && VARIANT == pKeyboard->m_currentRules.variant &&
            OPTIONS == pKeyboard->m_currentRules.options && FILEPATH == pKeyboard->m_xkbFilePath) {
            LOG(Log::DEBUG, "Not applying config to keyboard, it did not change.");
            return;
        }
    } catch (std::exception& e) {
        // can be libc errors for null std::string
        // we can ignore those and just apply
    }

    pKeyboard->m_repeatRate  = std::max(0, REPEATRATE);
    pKeyboard->m_repeatDelay = std::max(0, REPEATDELAY);
    pKeyboard->m_numlockOn   = NUMLOCKON;
    pKeyboard->m_xkbFilePath = FILEPATH;
    pKeyboard->setKeymap(IKeyboard::SStringRuleNames{LAYOUT, MODEL, VARIANT, OPTIONS, RULES});

    const auto LAYOUTSTR = pKeyboard->getActiveLayout();

    IPC::Socket2::sock()->postEvent({"activelayout", std::format("{},{}", pKeyboard->m_hlName, LAYOUTSTR)});
    Event::bus()->m_events.input.keyboard.layout.emit(pKeyboard, LAYOUTSTR);

    LOG(Log::DEBUG, "Set the keyboard layout to {} and variant to {} for keyboard \"{}\"", pKeyboard->m_currentRules.layout, pKeyboard->m_currentRules.variant,
        pKeyboard->m_hlName);
}

void Input::DeviceConfig::applyPointer(SP<IPointer> pointer) {
    auto       devname = pointer->m_hlName;

    const auto HASCONFIG = Config::mgr()->deviceConfigExists(devname);

    pointer->m_deviceTags.clear();
    if (HASCONFIG) {
        const auto ENABLED = deviceEnabled(devname);

        if (pointer->aq() && pointer->aq()->getLibinputHandle()) {
            const auto LIBINPUTDEV = pointer->aq()->getLibinputHandle();
            const auto mode        = ENABLED ? LIBINPUT_CONFIG_SEND_EVENTS_ENABLED : LIBINPUT_CONFIG_SEND_EVENTS_DISABLED;
            if (libinput_device_config_send_events_get_mode(LIBINPUTDEV) != mode)
                libinput_device_config_send_events_set_mode(LIBINPUTDEV, mode);
        }

        for (const auto tagString : CVarList2(Config::mgr()->getDeviceString(devname, "tags"))) {
            pointer->m_deviceTags.emplace(std::string_view(tagString));
        }
    }

    if (Config::mgr()->deviceConfigExplicitlySet(devname, "scroll_factor"))
        pointer->m_scrollFactor = std::clamp(Config::mgr()->getDeviceFloat(devname, "scroll_factor", "input:scroll_factor"), 0.F, 100.F);
    else
        pointer->m_scrollFactor = std::nullopt;

    if (pointer->aq() && pointer->aq()->getLibinputHandle()) {
        const auto LIBINPUTDEV = pointer->aq()->getLibinputHandle();

        double     touchw = 0, touchh = 0;
        const auto ISTOUCHPAD = libinput_device_has_capability(LIBINPUTDEV, LIBINPUT_DEVICE_CAP_POINTER) &&
            libinput_device_get_size(LIBINPUTDEV, &touchw, &touchh) == 0; // pointer with size is a touchpad

        if (Config::mgr()->getDeviceInt(devname, "clickfinger_behavior", "input:touchpad:clickfinger_behavior") == 0) // toggle software buttons or clickfinger
            libinput_device_config_click_set_method(LIBINPUTDEV, LIBINPUT_CONFIG_CLICK_METHOD_BUTTON_AREAS);
        else
            libinput_device_config_click_set_method(LIBINPUTDEV, LIBINPUT_CONFIG_CLICK_METHOD_CLICKFINGER);

        if (Config::mgr()->getDeviceInt(devname, "left_handed", "input:left_handed") == 0)
            libinput_device_config_left_handed_set(LIBINPUTDEV, 0);
        else
            libinput_device_config_left_handed_set(LIBINPUTDEV, 1);

        if (libinput_device_config_middle_emulation_is_available(LIBINPUTDEV)) { // middleclick on r+l mouse button pressed
            if (Config::mgr()->getDeviceInt(devname, "middle_button_emulation", "input:touchpad:middle_button_emulation") == 1)
                libinput_device_config_middle_emulation_set_enabled(LIBINPUTDEV, LIBINPUT_CONFIG_MIDDLE_EMULATION_ENABLED);
            else
                libinput_device_config_middle_emulation_set_enabled(LIBINPUTDEV, LIBINPUT_CONFIG_MIDDLE_EMULATION_DISABLED);

            const auto TAP_MAP = Config::mgr()->getDeviceString(devname, "tap_button_map", "input:touchpad:tap_button_map");
            if (TAP_MAP.empty() || TAP_MAP == "lrm")
                libinput_device_config_tap_set_button_map(LIBINPUTDEV, LIBINPUT_CONFIG_TAP_MAP_LRM);
            else if (TAP_MAP == "lmr")
                libinput_device_config_tap_set_button_map(LIBINPUTDEV, LIBINPUT_CONFIG_TAP_MAP_LMR);
            else
                LOG(Log::WARN, "Tap button mapping unknown");
        }

        const auto SCROLLMETHOD = Config::mgr()->getDeviceString(devname, "scroll_method", "input:scroll_method");
        if (SCROLLMETHOD.empty()) {
            libinput_device_config_scroll_set_method(LIBINPUTDEV, libinput_device_config_scroll_get_default_method(LIBINPUTDEV));
        } else if (SCROLLMETHOD == "no_scroll") {
            libinput_device_config_scroll_set_method(LIBINPUTDEV, LIBINPUT_CONFIG_SCROLL_NO_SCROLL);
        } else if (SCROLLMETHOD == "2fg") {
            libinput_device_config_scroll_set_method(LIBINPUTDEV, LIBINPUT_CONFIG_SCROLL_2FG);
        } else if (SCROLLMETHOD == "edge") {
            libinput_device_config_scroll_set_method(LIBINPUTDEV, LIBINPUT_CONFIG_SCROLL_EDGE);
        } else if (SCROLLMETHOD == "on_button_down") {
            libinput_device_config_scroll_set_method(LIBINPUTDEV, LIBINPUT_CONFIG_SCROLL_ON_BUTTON_DOWN);
        } else {
            LOG(Log::WARN, "Scroll method unknown");
        }

        if (Config::mgr()->getDeviceInt(devname, "tap-and-drag", "input:touchpad:tap-and-drag") == 0)
            libinput_device_config_tap_set_drag_enabled(LIBINPUTDEV, LIBINPUT_CONFIG_DRAG_DISABLED);
        else
            libinput_device_config_tap_set_drag_enabled(LIBINPUTDEV, LIBINPUT_CONFIG_DRAG_ENABLED);

        // libinput's enum is contiguous, starting at SINGLE_FINGER_ONLY
        const auto TAP_DRAG_FINGERS = std::clamp(Config::mgr()->getDeviceInt(devname, "tap_and_drag_max_fingers", "input:touchpad:tap_and_drag_max_fingers"), 1, 3);
        libinput_device_config_tap_set_multi_finger_drag_enabled(
            LIBINPUTDEV, sc<libinput_config_multi_finger_drag_state>(LIBINPUT_CONFIG_MULTI_FINGER_DRAG_SINGLE_FINGER_ONLY + TAP_DRAG_FINGERS - 1));

        const auto TAP_DRAG_LOCK = Config::mgr()->getDeviceInt(devname, "drag_lock", "input:touchpad:drag_lock");
        if (TAP_DRAG_LOCK >= 0 && TAP_DRAG_LOCK <= 2) {
            libinput_device_config_tap_set_drag_lock_enabled(LIBINPUTDEV, sc<libinput_config_drag_lock_state>(TAP_DRAG_LOCK));
        }

        if (libinput_device_config_tap_get_finger_count(LIBINPUTDEV)) // this is for tapping (like on a laptop)
            libinput_device_config_tap_set_enabled(
                LIBINPUTDEV, Config::mgr()->getDeviceInt(devname, "tap-to-click", "input:touchpad:tap-to-click") == 1 ? LIBINPUT_CONFIG_TAP_ENABLED : LIBINPUT_CONFIG_TAP_DISABLED);

        if (libinput_device_config_scroll_has_natural_scroll(LIBINPUTDEV)) {

            if (ISTOUCHPAD)
                libinput_device_config_scroll_set_natural_scroll_enabled(LIBINPUTDEV, Config::mgr()->getDeviceInt(devname, "natural_scroll", "input:touchpad:natural_scroll"));
            else
                libinput_device_config_scroll_set_natural_scroll_enabled(LIBINPUTDEV, Config::mgr()->getDeviceInt(devname, "natural_scroll", "input:natural_scroll"));
        }

        if (libinput_device_config_3fg_drag_get_finger_count(LIBINPUTDEV) >= 3) {
            const auto DRAG_3FG_STATE = sc<libinput_config_3fg_drag_state>(Config::mgr()->getDeviceInt(devname, "drag_3fg", "input:touchpad:drag_3fg"));
            libinput_device_config_3fg_drag_set_enabled(LIBINPUTDEV, DRAG_3FG_STATE);
        }

        if (libinput_device_config_dwt_is_available(LIBINPUTDEV)) {
            const auto DWT = sc<enum libinput_config_dwt_state>(Config::mgr()->getDeviceInt(devname, "disable_while_typing", "input:touchpad:disable_while_typing") != 0);
            libinput_device_config_dwt_set_enabled(LIBINPUTDEV, DWT);
        }

        const auto LIBINPUTSENS = std::clamp(Config::mgr()->getDeviceFloat(devname, "sensitivity", "input:sensitivity"), -1.f, 1.f);
        libinput_device_config_accel_set_speed(LIBINPUTDEV, LIBINPUTSENS);

        if (libinput_device_config_rotation_is_available(LIBINPUTDEV)) {
            const auto ROTATION = std::clamp(Config::mgr()->getDeviceInt(devname, "rotation", "input:rotation"), 0, 359);
            libinput_device_config_rotation_set_angle(LIBINPUTDEV, ROTATION);
        }

        pointer->m_flipX = Config::mgr()->getDeviceInt(devname, "flip_x", "input:touchpad:flip_x") != 0;
        pointer->m_flipY = Config::mgr()->getDeviceInt(devname, "flip_y", "input:touchpad:flip_y") != 0;

        const auto ACCELPROFILE = Config::mgr()->getDeviceString(devname, "accel_profile", "input:accel_profile");
        const auto SCROLLPOINTS = Config::mgr()->getDeviceString(devname, "scroll_points", "input:scroll_points");

        if (ACCELPROFILE.empty()) {
            libinput_device_config_accel_set_profile(LIBINPUTDEV, libinput_device_config_accel_get_default_profile(LIBINPUTDEV));
        } else if (ACCELPROFILE == "adaptive") {
            libinput_device_config_accel_set_profile(LIBINPUTDEV, LIBINPUT_CONFIG_ACCEL_PROFILE_ADAPTIVE);
        } else if (ACCELPROFILE == "flat") {
            libinput_device_config_accel_set_profile(LIBINPUTDEV, LIBINPUT_CONFIG_ACCEL_PROFILE_FLAT);
        } else if (ACCELPROFILE.starts_with("custom")) {
            CVarList accelValues = {ACCELPROFILE, 0, ' '};

            try {
                double              accelStep = std::stod(accelValues[1]);
                std::vector<double> accelPoints;
                for (size_t i = 2; i < accelValues.size(); ++i) {
                    accelPoints.push_back(std::stod(accelValues[i]));
                }

                const auto CONFIG = libinput_config_accel_create(LIBINPUT_CONFIG_ACCEL_PROFILE_CUSTOM);

                if (!SCROLLPOINTS.empty()) {
                    CVarList scrollValues = {SCROLLPOINTS, 0, ' '};
                    try {
                        double              scrollStep = std::stod(scrollValues[0]);
                        std::vector<double> scrollPoints;
                        for (size_t i = 1; i < scrollValues.size(); ++i) {
                            scrollPoints.push_back(std::stod(scrollValues[i]));
                        }

                        libinput_config_accel_set_points(CONFIG, LIBINPUT_ACCEL_TYPE_SCROLL, scrollStep, scrollPoints.size(), scrollPoints.data());
                    } catch (std::exception& e) { LOG(Log::ERR, "Invalid values in scroll_points"); }
                }

                libinput_config_accel_set_points(CONFIG, LIBINPUT_ACCEL_TYPE_MOTION, accelStep, accelPoints.size(), accelPoints.data());
                libinput_device_config_accel_apply(LIBINPUTDEV, CONFIG);
                libinput_config_accel_destroy(CONFIG);
            } catch (std::exception& e) { LOG(Log::ERR, "Invalid values in custom accel profile"); }
        } else {
            LOG(Log::WARN, "Unknown acceleration profile, falling back to default");
        }

        const auto SCROLLBUTTON = Config::mgr()->getDeviceInt(devname, "scroll_button", "input:scroll_button");

        libinput_device_config_scroll_set_button(LIBINPUTDEV, SCROLLBUTTON == 0 ? libinput_device_config_scroll_get_default_button(LIBINPUTDEV) : SCROLLBUTTON);

        const auto SCROLLBUTTONLOCK = Config::mgr()->getDeviceInt(devname, "scroll_button_lock", "input:scroll_button_lock");

        libinput_device_config_scroll_set_button_lock(LIBINPUTDEV,
                                                      SCROLLBUTTONLOCK == 0 ? LIBINPUT_CONFIG_SCROLL_BUTTON_LOCK_DISABLED : LIBINPUT_CONFIG_SCROLL_BUTTON_LOCK_ENABLED);

        LOG(Log::DEBUG, "Applied config to mouse {}, sens {:.2f}", pointer->m_hlName, LIBINPUTSENS);
    }
}

void Input::DeviceConfig::applyTouch(SP<ITouch> touch) {
    if (touch->aq() && touch->aq()->getLibinputHandle()) {
        const auto LIBINPUTDEV = touch->aq()->getLibinputHandle();

        const auto ENABLED = Config::mgr()->getDeviceInt(touch->m_hlName, "enabled", "input:touchdevice:enabled");
        const auto mode    = ENABLED ? LIBINPUT_CONFIG_SEND_EVENTS_ENABLED : LIBINPUT_CONFIG_SEND_EVENTS_DISABLED;
        if (libinput_device_config_send_events_get_mode(LIBINPUTDEV) != mode)
            libinput_device_config_send_events_set_mode(LIBINPUTDEV, mode);

        if (libinput_device_config_calibration_has_matrix(LIBINPUTDEV)) {
            LOG(Log::DEBUG, "Setting calibration matrix for device {}", touch->m_hlName);
            // default value of transform being -1 means it's unset.
            const int ROTATION = std::clamp(Config::mgr()->getDeviceInt(touch->m_hlName, "transform", "input:touchdevice:transform"), -1, 7);
            if (ROTATION > -1)
                libinput_device_config_calibration_set_matrix(LIBINPUTDEV, MATRICES[ROTATION]);
        }

        auto       output     = Config::mgr()->getDeviceString(touch->m_hlName, "output", "input:touchdevice:output");
        bool       bound      = !output.empty() && output != STRVAL_EMPTY;
        const bool AUTODETECT = output == "[[Auto]]";
        if (!bound && AUTODETECT) {
            // FIXME:
            // const auto DEFAULTOUTPUT = touch->wlr()->output_name;
            // if (DEFAULTOUTPUT) {
            //     output = DEFAULTOUTPUT;
            //     bound  = true;
            // }
        }
        touch->m_boundOutput = bound ? output : "";
        const auto PMONITOR  = bound ? State::monitorState()->query().name(output).run() : nullptr;
        if (PMONITOR) {
            LOG(Log::DEBUG, "Binding touch device {} to output {}", touch->m_hlName, PMONITOR->m_name);
            // wlr_cursor_map_input_to_output(Core::compositor()->m_sWLRCursor, &touch->wlr()->base, PMONITOR->output);
        } else if (bound)
            LOG(Log::ERR, "Failed to bind touch device {} to output '{}': monitor not found", touch->m_hlName, output);
    }
}

void Input::DeviceConfig::applyTablet(SP<CTablet> tablet) {
    tablet->m_enabled = Config::mgr()->getDeviceInt(tablet->m_hlName, "enabled", "input:tablet:enabled") != 0;

    if (tablet->aq()->getLibinputHandle()) {
        const auto NAME        = tablet->m_hlName;
        const auto LIBINPUTDEV = tablet->aq()->getLibinputHandle();

        const auto RELINPUT     = Config::mgr()->getDeviceInt(NAME, "relative_input", "input:tablet:relative_input");
        tablet->m_relativeInput = RELINPUT;

        const int ROTATION = std::clamp(Config::mgr()->getDeviceInt(NAME, "transform", "input:tablet:transform"), -1, 7);
        LOG(Log::DEBUG, "Setting calibration matrix for device {}", NAME);
        if (ROTATION > -1)
            libinput_device_config_calibration_set_matrix(LIBINPUTDEV, MATRICES[ROTATION]);

        if (Config::mgr()->getDeviceInt(NAME, "left_handed", "input:tablet:left_handed") == 0)
            libinput_device_config_left_handed_set(LIBINPUTDEV, 0);
        else
            libinput_device_config_left_handed_set(LIBINPUTDEV, 1);

        const auto OUTPUT = Config::mgr()->getDeviceString(NAME, "output", "input:tablet:output");
        if (OUTPUT != STRVAL_EMPTY) {
            LOG(Log::DEBUG, "Binding tablet {} to output {}", NAME, OUTPUT);
            tablet->m_boundOutput = OUTPUT;
        } else
            tablet->m_boundOutput = "";

        const auto REGION_POS  = Config::mgr()->getDeviceVec(NAME, "region_position", "input:tablet:region_position");
        const auto REGION_SIZE = Config::mgr()->getDeviceVec(NAME, "region_size", "input:tablet:region_size");
        tablet->m_boundBox     = {REGION_POS, REGION_SIZE};

        const auto ABSOLUTE_REGION_POS = Config::mgr()->getDeviceInt(NAME, "absolute_region_position", "input:tablet:absolute_region_position");
        tablet->m_absolutePos          = ABSOLUTE_REGION_POS;

        const auto ACTIVE_AREA_SIZE = Config::mgr()->getDeviceVec(NAME, "active_area_size", "input:tablet:active_area_size");
        const auto ACTIVE_AREA_POS  = Config::mgr()->getDeviceVec(NAME, "active_area_position", "input:tablet:active_area_position");
        if (ACTIVE_AREA_SIZE.x != 0 || ACTIVE_AREA_SIZE.y != 0) {
            // Rotations with an odd index (90 and 270 degrees, and their flipped variants) swap the X and Y axes.
            // Use swapped dimensions when the axes are rotated, otherwise keep the original ones.
            const Vector2D effectivePhysicalSize = (ROTATION % 2) ? Vector2D{tablet->aq()->physicalSize.y, tablet->aq()->physicalSize.x} : tablet->aq()->physicalSize;

            // Scale the active area coordinates into normalized space (0–1) using the effective dimensions.
            tablet->m_activeArea = CBox{ACTIVE_AREA_POS.x / effectivePhysicalSize.x, ACTIVE_AREA_POS.y / effectivePhysicalSize.y,
                                        (ACTIVE_AREA_POS.x + ACTIVE_AREA_SIZE.x) / effectivePhysicalSize.x, (ACTIVE_AREA_POS.y + ACTIVE_AREA_SIZE.y) / effectivePhysicalSize.y};
        }
    }
}

void Input::DeviceConfig::applyTabletTool(SP<CTabletTool> tool) {
    if (tool->aq()->getLibinputTool()) {
        const auto NAME         = tool->m_hlName;
        const auto LIBINPUTTOOL = tool->aq()->getLibinputTool();

        if (Config::mgr()->getDeviceInt(NAME, "eraser_button_mode", "input:tablettool:eraser_button_mode") == 1)
            libinput_tablet_tool_config_eraser_button_set_mode(LIBINPUTTOOL, LIBINPUT_CONFIG_ERASER_BUTTON_BUTTON);
        else
            libinput_tablet_tool_config_eraser_button_set_mode(LIBINPUTTOOL, LIBINPUT_CONFIG_ERASER_BUTTON_DEFAULT);

        const auto ERASER_BUTTON_OVERRIDE = Config::mgr()->getDeviceInt(NAME, "eraser_button_override", "input:tablettool:eraser_button_override");
        libinput_tablet_tool_config_eraser_button_set_button(
            LIBINPUTTOOL, ERASER_BUTTON_OVERRIDE == 0 ? libinput_tablet_tool_config_eraser_button_get_default_button(LIBINPUTTOOL) : ERASER_BUTTON_OVERRIDE);

        const auto PRESSURE_RANGE_MIN = Config::mgr()->getDeviceFloat(NAME, "pressure_range_min", "input:tablettool:pressure_range_min");
        const auto PRESSURE_RANGE_MAX = Config::mgr()->getDeviceFloat(NAME, "pressure_range_max", "input:tablettool:pressure_range_max");
        libinput_tablet_tool_config_pressure_range_set(
            LIBINPUTTOOL, PRESSURE_RANGE_MIN < 0.0 ? libinput_tablet_tool_config_pressure_range_get_default_minimum(LIBINPUTTOOL) : PRESSURE_RANGE_MIN,
            PRESSURE_RANGE_MAX < 0.0 ? libinput_tablet_tool_config_pressure_range_get_default_maximum(LIBINPUTTOOL) : PRESSURE_RANGE_MAX);
    }
}
