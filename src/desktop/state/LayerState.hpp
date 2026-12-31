#pragma once

#include "../../helpers/memory/Memory.hpp"
#include "../../helpers/signal/Signal.hpp"
#include "../DesktopTypes.hpp"

#include <vector>
#include "../../helpers/memory/ManagerRegistry.hpp"

namespace Event {
    class CEventBus;
}

namespace Desktop {
    class CLayerState : public Core::Manager<Event::CEventBus> {
      public:
        CLayerState();
        ~CLayerState() = default;

        const std::vector<PHLLS>& layers() const;

        void                      removeSafe(PHLLS ls);
        void                      clear();

        // drops the above-fullscreen flag from all layers on a monitor
        void clearAboveFullscreen(PHLMONITORREF monitor);

      private:
        std::vector<PHLLS> m_layers;

        struct {
            CHyprSignalListener viewCreate;
        } m_listeners;
    };

    UP<CLayerState>& layerState();
};
