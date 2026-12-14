#pragma once

#include "../../helpers/memory/Memory.hpp"
#include "../../helpers/signal/Signal.hpp"
#include "../DesktopTypes.hpp"
#include "WindowQuery.hpp"

#include <vector>
#include "../../helpers/memory/ManagerRegistry.hpp"

namespace Event {
    class CEventBus;
}

namespace Desktop {
    class CWindowState : public Core::Manager<Event::CEventBus> {
      public:
        CWindowState();
        ~CWindowState() = default;

        const std::vector<PHLWINDOW>& windows() const;

        CWindowQuery                  query() const;
        bool                          groupsLocked() const;
        void                          setGroupsLocked(bool locked);
        void                          raise(PHLWINDOW w);
        void                          lower(PHLWINDOW w);
        void                          clear();

        // kept for compat with old code, should be removed ASAP
        // once we remove the god-awful fadeout logic
        void removeSafe(PHLWINDOW w);

      private:
        std::vector<PHLWINDOW> m_windows;
        bool                   m_groupsLocked = false;

        void                   moveToTop(PHLWINDOW w);
        void                   moveToBottom(PHLWINDOW w);
        void                   moveToZ(PHLWINDOW w, bool top);

        struct {
            CHyprSignalListener viewCreate;
        } m_listeners;
    };

    UP<CWindowState>& windowState();
};
