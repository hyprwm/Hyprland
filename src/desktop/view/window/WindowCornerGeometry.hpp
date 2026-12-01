#pragma once

#include "../../../helpers/math/CornerRadii.hpp"

#include <cstdint>

namespace Desktop::View {
    Math::SCornerRadii effectiveWindowRounding(const Math::SCornerRadii& rawRadii, float power, const Hyprutils::Math::Vector2D& currentSize);

    // squares the corners touching any of the edges, a mask of eDecorationEdges
    Math::SCornerRadii roundingWithoutEdges(const Math::SCornerRadii& radii, uint32_t edges);

    bool isInWindowCorner(const Hyprutils::Math::Vector2D& point, const Hyprutils::Math::Vector2D& size, const Math::SCornerRadii& radii, float power, int borderSize);
}
