#pragma once

#include "../helpers/memory/Memory.hpp"

struct wl_display;
struct wl_event_loop;

namespace Aquamarine {
    class CBackend;
}

namespace Core {
    // The wayland display and the handles that come with it. Created with the compositor.
    class CDisplay {
      public:
        wl_display*              m_wlDisplay   = nullptr;
        wl_event_loop*           m_wlEventLoop = nullptr;

        SP<Aquamarine::CBackend> m_aqBackend;

        struct {
            int  fd             = -1;
            bool syncobjSupport = false;
        } m_drm;

        struct {
            int  fd             = -1;
            bool syncObjSupport = false;
        } m_drmRenderNode;

        bool supportsDrmSyncobjTimeline() const;
    };

    UP<CDisplay>& display();
}
