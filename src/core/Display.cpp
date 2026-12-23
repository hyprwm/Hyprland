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

void Core::CDisplay::setBackend(SP<Aquamarine::CBackend> backend) {
    m_backend = std::move(backend);
}

const SP<Aquamarine::CBackend>& Core::CDisplay::backend() const {
    return m_backend;
}

void Core::CDisplay::setDrmData(SDrmData&& data) {
    m_drmData = std::move(data);
}

const Core::CDisplay::SDrmData& Core::CDisplay::drmData() const {
    return m_drmData;
}

bool Core::CDisplay::supportsDrmSyncobjTimeline() const {
    return m_drmData.primary.syncobjTimeline || m_drmData.renderNode.syncobjTimeline;
}
