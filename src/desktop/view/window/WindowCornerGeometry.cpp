#include "WindowCornerGeometry.hpp"

#include "../../../render/decorations/DecorationPositioner.hpp"

Math::SCornerRadii Desktop::View::effectiveWindowRounding(const Math::SCornerRadii& rawRadii, float power, const Hyprutils::Math::Vector2D& currentSize) {
    // Make perceived roundness consistent, then constrain it to the current geometry.
    return (rawRadii * (power / 2.F)).clamped(currentSize);
}

Math::SCornerRadii Desktop::View::roundingWithoutEdges(const Math::SCornerRadii& radii, uint32_t edges) {
    const bool TOP    = edges & DECORATION_EDGE_TOP;
    const bool BOTTOM = edges & DECORATION_EDGE_BOTTOM;
    const bool LEFT   = edges & DECORATION_EDGE_LEFT;
    const bool RIGHT  = edges & DECORATION_EDGE_RIGHT;

    return {
        TOP || LEFT ? 0.F : radii.topLeft,
        TOP || RIGHT ? 0.F : radii.topRight,
        BOTTOM || RIGHT ? 0.F : radii.bottomRight,
        BOTTOM || LEFT ? 0.F : radii.bottomLeft,
    };
}

bool Desktop::View::isInWindowCorner(const Hyprutils::Math::Vector2D& point, const Hyprutils::Math::Vector2D& size, const Math::SCornerRadii& radii, float power, int borderSize) {
    if (borderSize >= radii.at(point, size))
        return false;

    return Math::isInRoundedCorner(point, size, radii, power);
}
