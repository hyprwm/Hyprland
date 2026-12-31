#pragma once

#include "../../helpers/math/Math.hpp"
#include "../../helpers/time/Timer.hpp"
#include "../../macros.hpp"

#include <array>
#include <cstdint>

namespace Pointer::Cursor {

    // The last presses of the pointer and touch devices, newest first. Used by screen shaders.
    class CPressHistory {
      public:
        void                                                        push(const Vector2D& pos, bool killing, bool touch);

        const std::array<Vector2D, POINTER_PRESSED_HISTORY_LENGTH>& positions() const;
        const std::array<CTimer, POINTER_PRESSED_HISTORY_LENGTH>&   timers() const;

        // bit n is set if press n happened in kill mode / was a touch
        uint32_t killedMask() const;
        uint32_t touchedMask() const;

      private:
        std::array<Vector2D, POINTER_PRESSED_HISTORY_LENGTH> m_positions   = {};
        std::array<CTimer, POINTER_PRESSED_HISTORY_LENGTH>   m_timers      = {};
        uint32_t                                             m_killedMask  = 0;
        uint32_t                                             m_touchedMask = 0;
    };
}
