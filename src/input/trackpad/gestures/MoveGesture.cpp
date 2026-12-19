#include "MoveGesture.hpp"

#include "../../../desktop/state/FocusState.hpp"
#include "../../../desktop/view/window/Window.hpp"
#include "../../../desktop/view/window/WindowPresentation.hpp"
#include "../../../render/Renderer.hpp"
#include "../../../layout/LayoutManager.hpp"
#include "../../../render/Damage.hpp"

void CMoveTrackpadGesture::begin(const ITrackpadGesture::STrackpadGestureBegin& e) {
    ITrackpadGesture::begin(e);

    m_window    = Desktop::focusState()->window();
    m_lastDelta = {};
}

void CMoveTrackpadGesture::update(const ITrackpadGesture::STrackpadGestureUpdate& e) {
    if (!m_window)
        return;

    const auto DELTA = e.swipe ? e.swipe->delta : e.pinch->delta;

    if (m_window->isFloating()) {
        Layout::mgr()->moveTarget(DELTA, m_window->layoutTarget());
        m_window->finishAnimation();
        return;
    }

    // tiled window -> displace, then execute a move dispatcher on end.

    Render::Damage::window(m_window.lock());

    // funny name but works on tiled too lmao
    m_lastDelta += DELTA;
    m_window->presentation().setFloatingOffset((m_lastDelta * 0.5F).clamp(Vector2D{-100.F, -100.F}, Vector2D{100.F, 100.F}));

    Render::Damage::window(m_window.lock());
}

void CMoveTrackpadGesture::end(const ITrackpadGesture::STrackpadGestureEnd& e) {

    if (!m_window)
        return;

    if (m_window->isFloating() || m_lastDelta.size() < 0.1F)
        return;

    // tiled: attempt to move window in the given direction

    const auto WINDOWPOS = m_window->position(Desktop::View::IGeometric::GEOMETRIC_GOAL) + m_window->presentation().floatingOffset();

    m_window->presentation().clearFloatingOffset();

    if (std::abs(m_lastDelta.x) > std::abs(m_lastDelta.y)) {
        // horizontal
        Layout::mgr()->moveInDirection(m_window->layoutTarget(), m_lastDelta.x > 0 ? "r" : "l");
    } else {
        // vertical
        Layout::mgr()->moveInDirection(m_window->layoutTarget(), m_lastDelta.y > 0 ? "b" : "t");
    }

    const auto GOAL = m_window->position(Desktop::View::IGeometric::GEOMETRIC_GOAL);

    m_window->flushPendingGeometry();
    m_window->positionAnimation()->setValueAndWarp(WINDOWPOS);
    m_window->move(GOAL);

    m_window.reset();
}
