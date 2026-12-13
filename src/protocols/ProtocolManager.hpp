#pragma once

#include "../defines.hpp"
#include "../helpers/memory/Memory.hpp"
#include "../helpers/signal/Signal.hpp"
#include "WaylandProtocol.hpp"
#include <unordered_map>

namespace PROTO {
    class CProtocolManager {
      public:
        CProtocolManager();
        ~CProtocolManager();

        bool isGlobalPrivileged(const wl_global* global);

      private:
        std::unordered_map<std::string, CHyprSignalListener> m_modeChangeListeners;

        void                                                 onMonitorModeChange(PHLMONITOR pMonitor);

        struct {
            CHyprSignalListener monitorAdded;
            CHyprSignalListener monitorRemoved;
        } m_listeners;
    };

    UP<CProtocolManager>& mgr();
}
