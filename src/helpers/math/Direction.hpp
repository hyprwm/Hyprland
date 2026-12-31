#pragma once

#include <cstdint>
#include <optional>

namespace Hyprutils::Math {
    class CBox;
}

namespace Math {
    enum eDirection : int8_t {
        DIRECTION_DEFAULT = -1,
        DIRECTION_UP,
        DIRECTION_RIGHT,
        DIRECTION_DOWN,
        DIRECTION_LEFT
    };

    inline eDirection fromChar(char x) {
        switch (x) {
            case 'r': return DIRECTION_RIGHT;
            case 'l': return DIRECTION_LEFT;
            case 't':
            case 'u': return DIRECTION_UP;
            case 'b':
            case 'd': return DIRECTION_DOWN;
            default: return DIRECTION_DEFAULT;
        }
    }

    inline const char* toString(eDirection d) {
        switch (d) {
            case DIRECTION_UP: return "up";
            case DIRECTION_DOWN: return "down";
            case DIRECTION_LEFT: return "left";
            case DIRECTION_RIGHT: return "right";
            default: return "default";
        }
    }

    constexpr double EDGE_STICK_THRESHOLD = 2.0;

    // whether two edges are close enough to be considered touching
    bool edgesStick(double a, double b);

    // if `to` borders `from` on side `dir`, returns the length of their shared edge (>= 0), nullopt otherwise.
    // allowOverlap tolerates `to` overlapping `from` by up to half of the smaller size, as long as neither contains the other.
    std::optional<double> adjacentEdgeLength(const Hyprutils::Math::CBox& from, const Hyprutils::Math::CBox& to, eDirection dir, bool allowOverlap);
};