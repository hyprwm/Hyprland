#pragma once

#include "../DesktopTypes.hpp"
#include "../../helpers/signal/Signal.hpp"

#include <vector>
#include "../../helpers/memory/ManagerRegistry.hpp"

namespace Event {
    class CEventBus;
}

namespace Desktop::History {
    class CWindowHistoryTracker : public Core::Manager<Event::CEventBus> {
      public:
        CWindowHistoryTracker();
        ~CWindowHistoryTracker() = default;

        CWindowHistoryTracker(const CWindowHistoryTracker&) = delete;
        CWindowHistoryTracker(CWindowHistoryTracker&)       = delete;
        CWindowHistoryTracker(CWindowHistoryTracker&&)      = delete;

        // History is ordered old -> new, meaning .front() is oldest, while .back() is newest

        const std::vector<PHLWINDOWREF>& fullHistory();
        std::vector<PHLWINDOWREF>        historyForWorkspace(PHLWORKSPACE ws);

      private:
        std::vector<PHLWINDOWREF> m_history;

        void                      track(PHLWINDOW w);
        void                      gc();

        struct {
            CHyprSignalListener windowOpenEarly;
            CHyprSignalListener windowActive;
            CHyprSignalListener windowClose;
        } m_listeners;
    };

    UP<CWindowHistoryTracker>& windowTracker();
};