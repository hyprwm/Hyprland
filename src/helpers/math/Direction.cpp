#include "Direction.hpp"

#include <algorithm>
#include <cmath>

#include <hyprutils/math/Box.hpp>

using namespace Math;

bool Math::edgesStick(double a, double b) {
    return std::abs(a - b) < EDGE_STICK_THRESHOLD;
}

// checks a's min edge against b's max edge
static bool isAdjacent(double aMin, double aMax, double bMin, double bMax, bool allowOverlap) {
    if (edgesStick(aMin, bMax))
        return true;

    const double DELTA = aMin - bMax;
    if (!allowOverlap || DELTA >= 0)
        return false;

    // reject if one contains the other
    if ((bMin <= aMin && bMax >= aMax) || (aMin <= bMin && aMax >= bMax))
        return false;

    constexpr double MAX_OVERLAP_RATIO = 0.5;
    return -DELTA <= std::min(aMax - aMin, bMax - bMin) * MAX_OVERLAP_RATIO;
}

static double sharedLength(double aMin, double aMax, double bMin, double bMax) {
    return std::max(0.0, std::min(aMax, bMax) - std::max(aMin, bMin));
}

std::optional<double> Math::adjacentEdgeLength(const Hyprutils::Math::CBox& from, const Hyprutils::Math::CBox& to, eDirection dir, bool allowOverlap) {
    const double FROM_L = from.x, FROM_R = from.x + from.width, FROM_T = from.y, FROM_B = from.y + from.height;
    const double TO_L = to.x, TO_R = to.x + to.width, TO_T = to.y, TO_B = to.y + to.height;

    switch (dir) {
        case DIRECTION_LEFT:
            if (!isAdjacent(FROM_L, FROM_R, TO_L, TO_R, allowOverlap))
                return std::nullopt;
            return sharedLength(FROM_T, FROM_B, TO_T, TO_B);
        case DIRECTION_RIGHT:
            if (!isAdjacent(TO_L, TO_R, FROM_L, FROM_R, allowOverlap))
                return std::nullopt;
            return sharedLength(FROM_T, FROM_B, TO_T, TO_B);
        case DIRECTION_UP:
            if (!isAdjacent(FROM_T, FROM_B, TO_T, TO_B, allowOverlap))
                return std::nullopt;
            return sharedLength(FROM_L, FROM_R, TO_L, TO_R);
        case DIRECTION_DOWN:
            if (!isAdjacent(TO_T, TO_B, FROM_T, FROM_B, allowOverlap))
                return std::nullopt;
            return sharedLength(FROM_L, FROM_R, TO_L, TO_R);
        default: return std::nullopt;
    }
}
