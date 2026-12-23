#pragma once

#include "ViewListeners.hpp"
#include "../helpers/memory/Memory.hpp"
#include "../helpers/memory/ManagerRegistry.hpp"
#include "../helpers/signal/Signal.hpp"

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
        CViewListeners      m_popups;
        CHyprSignalListener m_viewCreated;
    };

    UP<CPopupLifecycle>& popupLifecycle();
}
