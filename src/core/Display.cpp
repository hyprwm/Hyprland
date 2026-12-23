#include "Display.hpp"

#include <wayland-server-core.h>

UP<Core::CDisplay>& Core::display() {
    static UP<CDisplay> p;
    return p;
}

Core::CDisplay::CDisplay(wl_display* display) : m_display(display), m_loop(wl_display_get_event_loop(display)) {
    ;
}

wl_display* Core::CDisplay::display() const {
    return m_display;
}

wl_event_loop* Core::CDisplay::loop() const {
    return m_loop;
}

bool Core::CDisplay::supportsDrmSyncobjTimeline() const {
    return m_drm.syncobjSupport || m_drmRenderNode.syncObjSupport;
}
