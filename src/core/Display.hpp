#pragma once

#include "../helpers/memory/Memory.hpp"

struct wl_display;
struct wl_event_loop;

namespace Aquamarine {
    class CBackend;
}

namespace Core {
    // The wayland display and the handles that come with it. Created once the display exists, doesn't own it.
    class CDisplay {
      public:
        explicit CDisplay(wl_display* display);

        wl_display*              display() const;
        wl_event_loop*           loop() const;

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

      private:
        wl_display*    m_display = nullptr;
        wl_event_loop* m_loop    = nullptr;
    };

    UP<CDisplay>& display();
}
