#include "PressHistory.hpp"

#include <algorithm>

using namespace Pointer::Cursor;

void CPressHistory::push(const Vector2D& pos, bool killing, bool touch) {
    // shift the new pos and time in
    std::ranges::rotate(m_positions, m_positions.end() - 1);
    m_positions[0] = pos;

    std::ranges::rotate(m_timers, m_timers.end() - 1);
    m_timers[0].reset();

    // shift killed flag in
    m_killedMask <<= 1;
    m_killedMask |= killing ? 1 : 0;
#if POINTER_PRESSED_HISTORY_LENGTH < 32
    m_killedMask &= (1U << POINTER_PRESSED_HISTORY_LENGTH) - 1;
#endif

    // shift touch flag in
    m_touchedMask <<= 1;
    m_touchedMask |= touch ? 1 : 0;
#if POINTER_PRESSED_HISTORY_LENGTH < 32
    m_touchedMask &= (1U << POINTER_PRESSED_HISTORY_LENGTH) - 1;
#endif
}

const std::array<Vector2D, POINTER_PRESSED_HISTORY_LENGTH>& CPressHistory::positions() const {
    return m_positions;
}

const std::array<CTimer, POINTER_PRESSED_HISTORY_LENGTH>& CPressHistory::timers() const {
    return m_timers;
}

uint32_t CPressHistory::killedMask() const {
    return m_killedMask;
}

uint32_t CPressHistory::touchedMask() const {
    return m_touchedMask;
}
