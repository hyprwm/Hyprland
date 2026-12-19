#include "ResizeGesture.hpp"

#include "../../../desktop/state/FocusState.hpp"
#include "../../../desktop/view/window/Window.hpp"
#include "../../../render/Renderer.hpp"
#include "../../../layout/LayoutManager.hpp"
#include "../../../render/Damage.hpp"

void CResizeTrackpadGesture::begin(const ITrackpadGesture::STrackpadGestureBegin& e) {
    ITrackpadGesture::begin(e);

    m_window = Desktop::focusState()->window();
}

void CResizeTrackpadGesture::update(const ITrackpadGesture::STrackpadGestureUpdate& e) {
    if (!m_window)
        return;

    Render::Damage::window(m_window.lock());

    Layout::mgr()->resizeTarget((e.swipe ? e.swipe->delta : e.pinch->delta), m_window->layoutTarget(),
                                Layout::cornerFromBox(m_window->getWindowMainSurfaceBox(), Input::mgr()->getMouseCoordsInternal()));
    m_window->finishAnimation();

    Render::Damage::window(m_window.lock());
}

void CResizeTrackpadGesture::end(const ITrackpadGesture::STrackpadGestureEnd& e) {
    m_window.reset();
}
