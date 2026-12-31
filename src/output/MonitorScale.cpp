#include "MonitorScale.hpp"

#include <hyprutils/math/Vector2D.hpp>
#include <hyprutils/memory/Casts.hpp>
#include <cmath>
#include <cstdint>
#include <numeric>

using Hyprutils::Math::Vector2D;
using Hyprutils::Memory::sc;

std::optional<float> Monitor::cleanScale(const Vector2D& pixelSize, float requested) {
    auto logicalSize = pixelSize / requested;
    if (logicalSize == logicalSize.round())
        return requested;

    const double snapped = std::round(requested * SCALE_DENOMINATOR) / SCALE_DENOMINATOR;
    logicalSize          = pixelSize / snapped;
    if (logicalSize == logicalSize.round())
        return snapped;

    return std::nullopt;
}

std::vector<float> Monitor::availableScales(const Vector2D& pixelSize) {
    if (pixelSize.x <= 0 || pixelSize.y <= 0)
        return {};

    // Every integral logical size is a multiple of the reduced width:height ratio.
    // For example, 2560x1600 has logical sizes 8n x 5n and scales 320/n.
    const auto         divisor = std::gcd(sc<int64_t>(pixelSize.x), sc<int64_t>(pixelSize.y));
    std::vector<float> scales;
    for (auto multiple = sc<int64_t>(divisor / MIN_SCALE); multiple > 0; --multiple) {
        const float scale = sc<double>(divisor) / multiple;
        if (cleanScale(pixelSize, scale) == scale)
            scales.push_back(scale);
    }

    return scales;
}
