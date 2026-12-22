#pragma once

#include "../helpers/memory/Memory.hpp"

struct wl_display;
struct wl_event_loop;

namespace Core {
    // The wayland display and the handles that come with it. Created with the compositor.
    class CDisplay {
      public:
        wl_display*    m_wlDisplay   = nullptr;
        wl_event_loop* m_wlEventLoop = nullptr;
    };

    UP<CDisplay>& display();
}
