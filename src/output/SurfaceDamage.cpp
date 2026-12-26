#include "SurfaceDamage.hpp"

#include <cmath>

using namespace Hyprutils::Math;

void Monitor::clipSurfaceDamage(CRegion& damage, const Vector2D& size) {
    // An integral client size can leave a fractional logical strip covered by its projected texture.
    if (!damage.empty() && size != size.floor()) {
        // Whole-region unions avoid repeatedly merging individual rectangles in fragmented damage.
        damage.add(damage.copy().translate({1, 0}));
        damage.add(damage.copy().translate({-1, 0}));
        damage.add(damage.copy().translate({0, 1}));
        damage.add(damage.copy().translate({0, -1}));
    }

    damage.intersect(CBox{{}, {std::ceil(size.x), std::ceil(size.y)}});
}

CRegion Monitor::surfaceDamageToPixels(const CRegion& damage, const Vector2D& position, double scale) {
    auto       pixels = damage.copy().scale(scale);
    const auto OFFSET = position * scale;

    // Cover both integer translations of a fractional origin, without quantizing it in logical space.
    if (OFFSET.x != std::floor(OFFSET.x))
        pixels.add(pixels.copy().translate({1, 0}));
    if (OFFSET.y != std::floor(OFFSET.y))
        pixels.add(pixels.copy().translate({0, 1}));

    return pixels.translate(OFFSET.floor());
}

CBox Monitor::pixelBoxForLogical(const CBox& box, double scale) {
    if (!std::isfinite(box.x) || !std::isfinite(box.y) || !std::isfinite(box.w) || !std::isfinite(box.h) || !std::isfinite(scale) || box.w <= 0.0 || box.h <= 0.0 || scale <= 0.0)
        return {};

    const double x1 = std::floor(box.x * scale);
    const double y1 = std::floor(box.y * scale);
    const double x2 = std::ceil((box.x + box.w) * scale);
    const double y2 = std::ceil((box.y + box.h) * scale);
    return {x1, y1, x2 - x1, y2 - y1};
}
