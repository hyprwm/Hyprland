#pragma once

#include "ViewListeners.hpp"
#include "../helpers/memory/Memory.hpp"
#include "../helpers/memory/ManagerRegistry.hpp"
#include "../helpers/signal/Signal.hpp"
#include "../helpers/math/Math.hpp"
#include "../desktop/DesktopTypes.hpp"

namespace Event {
    class CEventBus;
}

namespace Desktop::View {
    class CPopup;
}

namespace Lifecycle {
    // Runs mapping, unmapping and destroying a popup, across the modules involved.
    class CPopupLifecycle : public Core::Manager<Event::CEventBus> {
      public:
        CPopupLifecycle();

        void map(SP<Desktop::View::CPopup> popup);
        void unmap(SP<Desktop::View::CPopup> popup);
        void destroy(SP<Desktop::View::CPopup> popup);

      private:
        // map steps, in order
        bool mapBegin(SP<Desktop::View::CPopup> popup);
        void mapDamage(SP<Desktop::View::CPopup> popup, const Vector2D& coords);
        void mapRefocusPointer();
        void mapAttach(SP<Desktop::View::CPopup> popup, PHLMONITOR monitor);
        void mapAnimateIn(SP<Desktop::View::CPopup> popup);

        // unmap steps, in order
        bool                unmapBegin(SP<Desktop::View::CPopup> popup);
        void                unmapDamage(SP<Desktop::View::CPopup> popup);
        void                unmapAnimateOut(SP<Desktop::View::CPopup> popup);
        void                unmapMarkUnmapped(SP<Desktop::View::CPopup> popup);
        void                unmapDamageChildren(SP<Desktop::View::CPopup> popup);
        void                unmapRefocusPointer(SP<Desktop::View::CPopup> popup);

        CViewListeners      m_popups;
        CHyprSignalListener m_viewCreated;
    };

    UP<CPopupLifecycle>& popupLifecycle();
}
