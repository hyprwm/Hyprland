#pragma once

#include "ViewListeners.hpp"
#include "../helpers/memory/Memory.hpp"
#include "../helpers/memory/ManagerRegistry.hpp"
#include "../helpers/signal/Signal.hpp"
#include "../desktop/DesktopTypes.hpp"

namespace Event {
    class CEventBus;
}

namespace Lifecycle {
    // Runs mapping, unmapping and destroying a layer surface, across the modules involved.
    class CLayerLifecycle : public Core::Manager<Event::CEventBus> {
      public:
        CLayerLifecycle();

        void map(PHLLS layer);
        void unmap(PHLLS layer);
        void destroy(PHLLS layer);

      private:
        // map steps, in order
        void mapBegin(PHLLS layer);
        void mapPlace(PHLLS layer, PHLMONITOR monitor);
        void mapFocus(PHLLS layer);
        void mapAnimateIn(PHLLS layer, PHLMONITOR monitor);

        // unmap steps, in order
        bool                unmapBegin(PHLLS layer);
        void                unmapAnimateOut(PHLLS layer);
        void                unmapRefocus(PHLLS layer, PHLMONITOR monitor);
        void                unmapFinish(PHLLS layer, PHLMONITOR monitor);

        CViewListeners      m_layers;
        CHyprSignalListener m_viewCreated;
    };

    UP<CLayerLifecycle>& layerLifecycle();
}
