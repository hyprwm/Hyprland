#pragma once

#include <hyprutils/math/Region.hpp>

namespace Monitor {
    void                     clipSurfaceDamage(Hyprutils::Math::CRegion& damage, const Hyprutils::Math::Vector2D& size);
    Hyprutils::Math::CRegion surfaceDamageToPixels(const Hyprutils::Math::CRegion& damage, const Hyprutils::Math::Vector2D& position, double scale);
    Hyprutils::Math::CBox    pixelBoxForLogical(const Hyprutils::Math::CBox& box, double scale);
}
