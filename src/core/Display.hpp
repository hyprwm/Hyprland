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

        wl_display*                     display() const;
        wl_event_loop*                  loop() const;

        void                            setBackend(SP<Aquamarine::CBackend> backend);
        const SP<Aquamarine::CBackend>& backend() const;

        struct SDrmNode {
            int  fd              = -1;
            bool syncobjTimeline = false;
        };

        struct SDrmData {
            SDrmNode primary;
            SDrmNode renderNode;
        };

        void            setDrmData(SDrmData&& data);
        const SDrmData& drmData() const;

        bool            supportsDrmSyncobjTimeline() const;

      private:
        wl_display*              m_display = nullptr;
        wl_event_loop*           m_loop    = nullptr;
        SP<Aquamarine::CBackend> m_backend;
        SDrmData                 m_drmData;
    };

    UP<CDisplay>& display();
}
