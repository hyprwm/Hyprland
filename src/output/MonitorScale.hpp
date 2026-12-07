#pragma once

#include <optional>
#include <vector>

namespace Hyprutils::Math {
    class Vector2D;
}

namespace Monitor {
    constexpr double     MIN_SCALE         = 0.25;
    constexpr double     SCALE_DENOMINATOR = 120.0;

    std::optional<float> cleanScale(const Hyprutils::Math::Vector2D& pixelSize, float requested);
    std::vector<float>   availableScales(const Hyprutils::Math::Vector2D& pixelSize);
}
