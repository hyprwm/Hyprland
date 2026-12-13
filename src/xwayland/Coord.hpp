#pragma once

#include "../desktop/DesktopTypes.hpp"
#include "../helpers/math/Math.hpp"

namespace XWayland::Coord {
    Vector2D toWayland(const Vector2D& coord, PHLMONITOR preferredMonitor = nullptr);
    Vector2D toXWayland(const Vector2D& coord, PHLMONITOR preferredMonitor = nullptr);
}
