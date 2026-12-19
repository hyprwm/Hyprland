#include "FloatGesture.hpp"

#include "../../../render/Renderer.hpp"
#include "../../../desktop/state/FocusState.hpp"
#include "../../../desktop/view/window/Window.hpp"
#include "../../../render/decorations/DecorationPositioner.hpp"
#include "../../../layout/LayoutManager.hpp"
#include "../../../layout/target/WindowTarget.hpp"
#include "../../../render/Damage.hpp"

constexpr const float MAX_DISTANCE = 250.F;

//
static Vector2D lerpVal(const Vector2D& from, const Vector2D& to, const float& t) {
    return Vector2D{
        from.x + ((to.x - from.x) * t),
        from.y + ((to.y - from.y) * t),
    };
}

CFloatTrackpadGesture::CFloatTrackpadGesture(const std::string_view& data) {
    std::string lc = std::string{data};
    std::ranges::transform(lc, lc.begin(), ::tolower);

    if (lc.starts_with("float"))
        m_mode = FLOAT_MODE_FLOAT;
    else if (lc.starts_with("tile"))
        m_mode = FLOAT_MODE_TILE;
    else
        m_mode = FLOAT_MODE_TOGGLE;
}

void CFloatTrackpadGesture::begin(const ITrackpadGesture::STrackpadGestureBegin& e) {
    ITrackpadGesture::begin(e);

    m_window = Desktop::focusState()->window();

    if (!m_window)
        return;

    if ((m_window->isFloating() && m_mode == FLOAT_MODE_FLOAT) || (!m_window->isFloating() && m_mode == FLOAT_MODE_TILE)) {
        m_window.reset();
        return;
    }

    m_posFrom  = m_window->position(Desktop::View::IGeometric::GEOMETRIC_CURRENT);
    m_sizeFrom = m_window->size(Desktop::View::IGeometric::GEOMETRIC_CURRENT);

    Layout::mgr()->changeFloatingMode(m_window->layoutTarget());
    m_window->flushPendingGeometry();

    m_posTo  = m_window->position(Desktop::View::IGeometric::GEOMETRIC_GOAL);
    m_sizeTo = m_window->size(Desktop::View::IGeometric::GEOMETRIC_GOAL);

    m_lastDelta = 0.F;
}

void CFloatTrackpadGesture::update(const ITrackpadGesture::STrackpadGestureUpdate& e) {
    if (!m_window)
        return;

    Render::Damage::window(m_window.lock());

    m_lastDelta += distance(e);

    const auto FADEPERCENT = std::clamp(m_lastDelta / MAX_DISTANCE, 0.F, 1.F);

    m_window->positionAnimation()->setValueAndWarp(lerpVal(m_posFrom, m_posTo, FADEPERCENT));
    m_window->sizeAnimation()->setValueAndWarp(lerpVal(m_sizeFrom, m_sizeTo, FADEPERCENT));

    Render::decorationPositioner()->onWindowUpdate(m_window.lock());

    Render::Damage::window(m_window.lock());
}

void CFloatTrackpadGesture::end(const ITrackpadGesture::STrackpadGestureEnd& e) {
    if (!m_window)
        return;

    const auto COMPLETION = std::clamp(m_lastDelta / MAX_DISTANCE, 0.F, 1.F);

    if (COMPLETION < 0.2F) {
        // revert the animation
        Render::Damage::window(m_window.lock());
        Layout::mgr()->changeFloatingMode(m_window->layoutTarget());
        return;
    }

    m_window->move(m_posTo);
    m_window->resize(m_sizeTo);

    // the gesture warps m_realSize->goal() around during update(), which races the deferred
    // sendWindowSize() queued when the size animation began and can leave the client configured to
    // an intermediate size. force a configure to the final size so the client matches its box.
    m_window->sendWindowSize(true);
}
