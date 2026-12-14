#pragma once

#include <vector>
#include <limits>
#include <expected>
#include <format>
#include <utility>

#include "../../helpers/memory/Memory.hpp"
#include "../../helpers/Color.hpp"

#include "./types/IValueDefinition.hpp"
#include "./types/BoolDefinition.hpp"
#include "./types/ColorDefinition.hpp"
#include "./types/CornersDefinition.hpp"
#include "./types/CssGapDefinition.hpp"
#include "./types/FloatDefinition.hpp"
#include "./types/FontWeightDefinition.hpp"
#include "./types/GradientDefinition.hpp"
#include "./types/IntDefinition.hpp"
#include "./types/StringDefinition.hpp"
#include "./types/Vec2Definition.hpp"
#include "./types/ValueRef.hpp"

namespace Config::Values {

    inline auto vec2Range(float minX, float minY, float maxX, float maxY) {
        return [=](const Config::VEC2& v) -> std::expected<void, std::string> {
            if (v.x < minX || v.x > maxX || v.y < minY || v.y > maxY)
                return std::unexpected(std::format("value out of range [{}, {}] - [{}, {}]", minX, minY, maxX, maxY));
            return {};
        };
    }

    // Takes a list of string choices for values.
    // putting * at the end makes it a prefix.
    inline auto strChoice(std::vector<std::string> rawVec) {
        return [vec = std::move(rawVec)](const Config::STRING& v) -> std::expected<void, std::string> {
            for (const auto& e : vec) {
                if (e.empty())
                    continue;

                if (e.back() == '*') {
                    if (v.starts_with(std::string_view{e}.substr(0, e.length() - 1)))
                        return {}; // pass
                    continue;
                }

                if (e == v)
                    return {}; // pass
            }

            // bad input
            std::string allowed = "";
            for (const auto& e : vec) {
                allowed += std::format("\"{}\", ", e);
            }

            allowed.resize(allowed.size() - 2);

            return std::unexpected(std::format("bad value \"{}\", allowed values are: {}", v, allowed));
        };
    }

    using Bool       = CBoolDefinition;
    using Color      = CColorDefinition;
    using Corners    = CCornersDefinition;
    using CssGap     = CCssGapDefinition;
    using Float      = CFloatDefinition;
    using FontWeight = CFontWeightDefinition;
    using Gradient   = CGradientDefinition;
    using Int        = CIntDefinition;
    using String     = CStringDefinition;
    using Vec2       = CVec2Definition;

    template <typename T>
    struct SDefinitionOptions;

    template <>
    struct SDefinitionOptions<CBoolDefinition> {
        using type = SBoolDefinitionOptions;
    };

    template <>
    struct SDefinitionOptions<CColorDefinition> {
        using type = SColorDefinitionOptions;
    };

    template <>
    struct SDefinitionOptions<CCornersDefinition> {
        using type = SCornersDefinitionOptions;
    };

    template <>
    struct SDefinitionOptions<CCssGapDefinition> {
        using type = SCssGapDefinitionOptions;
    };

    template <>
    struct SDefinitionOptions<CFloatDefinition> {
        using type = SFloatDefinitionOptions;
    };

    template <>
    struct SDefinitionOptions<CFontWeightDefinition> {
        using type = SFontWeightDefinitionOptions;
    };

    template <>
    struct SDefinitionOptions<CGradientDefinition> {
        using type = SGradientDefinitionOptions;
    };

    template <>
    struct SDefinitionOptions<CIntDefinition> {
        using type = SIntDefinitionOptions;
    };

    template <>
    struct SDefinitionOptions<CStringDefinition> {
        using type = SStringDefinitionOptions;
    };

    template <>
    struct SDefinitionOptions<CVec2Definition> {
        using type = SVec2DefinitionOptions;
    };

    template <typename T>
    using definitionOptions_t = typename SDefinitionOptions<T>::type;

    template <typename T, typename Def>
    SP<T> makeConfigValue(const char* name, const char* description, Def&& def, definitionOptions_t<T> options) {
        return makeShared<T>(name, description, std::forward<Def>(def), std::move(options));
    }

    template <typename T, typename... Args>
    SP<T> makeConfigValue(Args&&... args) {
        return makeShared<T>(std::forward<Args>(args)...);
    }

    using OptionMap = std::unordered_map<std::string, Config::INTEGER>;

    // Device config values follow the parents. They have the same name,
    // and restrictions, except without the category.
    inline const std::vector<std::string> CONFIG_DEVICE_VALUE_NAMES = {
        "input:sensitivity",
        "input:accel_profile",
        "input:rotation",
        "input:kb_file",
        "input:kb_layout",
        "input:kb_variant",
        "input:kb_options",
        "input:kb_rules",
        "input:kb_model",
        "input:repeat_rate",
        "input:repeat_delay",
        "input:natural_scroll",
        "input:touchpad:natural_scroll",
        "input:touchpad:tap_button_map",
        "input:numlock_by_default",
        "input:resolve_binds_by_sym",
        "input:touchpad:disable_while_typing",
        "input:touchpad:clickfinger_behavior",
        "input:touchpad:middle_button_emulation",
        "input:touchpad:tap-to-click",
        "input:touchpad:tap-and-drag",
        "input:touchpad:drag_lock",
        "input:left_handed",
        "input:tablet:left_handed",
        "input:scroll_method",
        "input:scroll_button",
        "input:scroll_button_lock",
        "input:scroll_points",
        "input:scroll_factor",
        "input:touchpad:scroll_factor",
        "input:touchdevice:transform",
        "input:tablet:transform",
        "input:touchdevice:output",
        "input:tablet:output",
        "input:touchdevice:enabled",
        "input:tablet:enabled",
        "input:tablet:region_position",
        "input:tablet:absolute_region_position",
        "input:tablet:region_size",
        "input:tablet:relative_input",
        "input:tablet:active_area_position",
        "input:tablet:active_area_size",
        "input:tablettool:eraser_button_mode",
        "input:tablettool:eraser_button_override",
        "input:tablettool:pressure_range_min",
        "input:tablettool:pressure_range_max",
        "input:touchpad:flip_x",
        "input:touchpad:flip_y",
        "input:touchpad:drag_3fg",
        "input:virtualkeyboard:share_states",
        "input:virtualkeyboard:release_pressed_on_close",
    };

    std::vector<SP<IValueDefinition>>              getConfigValues();
    inline const std::vector<SP<IValueDefinition>> CONFIG_VALUES = getConfigValues();

    std::string                                    getAsJson();
};
