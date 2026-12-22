#pragma once

#include "../../defines.hpp"
#include "../../helpers/memory/Memory.hpp"
#include "../../helpers/signal/Signal.hpp"
#include "../platform/WaylandProtocol.hpp"
#include <unordered_map>
#include "../../helpers/memory/ManagerRegistry.hpp"

namespace Config {
    class IConfigManager;
    class CMonitorRuleManager;
}
namespace Event {
    class CEventBus;
}
namespace Render {
    class IHyprRenderer;
}
namespace EventLoop {
    class CEventLoopManager;
}

namespace PROTO {
    class CProtocolManager : public Core::Manager<Config::IConfigManager, Event::CEventBus, Config::CMonitorRuleManager, Render::IHyprRenderer, EventLoop::CEventLoopManager> {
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
