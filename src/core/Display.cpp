#include "Display.hpp"

UP<Core::CDisplay>& Core::display() {
    static UP<CDisplay> p;
    return p;
}

bool Core::CDisplay::supportsDrmSyncobjTimeline() const {
    return m_drm.syncobjSupport || m_drmRenderNode.syncObjSupport;
}
