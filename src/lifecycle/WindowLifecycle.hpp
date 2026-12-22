#pragma once

#include <vector>

#include "../helpers/memory/Memory.hpp"
#include "../helpers/memory/ManagerRegistry.hpp"
#include "../helpers/signal/Signal.hpp"
#include "../desktop/DesktopTypes.hpp"

namespace Event {
    class CEventBus;
}

namespace Lifecycle {
    // Runs mapping and unmapping a window, across the modules involved.
    class CWindowLifecycle : public Core::Manager<Event::CEventBus> {
      public:
        CWindowLifecycle();

        void map(PHLWINDOW window);
        void unmap(PHLWINDOW window);

      private:
        struct SWindowListeners {
            PHLWINDOWREF        window;
            CHyprSignalListener map;
            CHyprSignalListener unmap;
            CHyprSignalListener backendDestroyed;
        };

        std::vector<SWindowListeners> m_windows;

        struct {
            CHyprSignalListener windowCreated;
            CHyprSignalListener windowDestroyed;
        } m_listeners;
    };

    UP<CWindowLifecycle>& windowLifecycle();
}
