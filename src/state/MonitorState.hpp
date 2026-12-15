#pragma once

#include <vector>
#include <unordered_map>
#include <aquamarine/output/Output.hpp>

#include "MonitorStateTracker.hpp"

#include "../desktop/DesktopTypes.hpp"
#include "../helpers/signal/Signal.hpp"
#include "../SharedDefs.hpp"
#include "../helpers/memory/ManagerRegistry.hpp"

namespace Event {
    class CEventBus;
}

namespace State {
    class CMonitorStateTracker : public IMonitorStateTracker, public Core::Manager<Event::CEventBus> {
      public:
        CMonitorStateTracker();
        virtual ~CMonitorStateTracker() override = default;

        virtual const std::vector<PHLMONITOR>& allMonitors() const override;
        virtual const std::vector<PHLMONITOR>& monitors() const override;

        void                                   add(PHLMONITOR mon);
        void                                   add(SP<Aquamarine::IOutput> output);
        void                                   remove(PHLMONITOR mon);

        void                                   finish();

        PHLMONITOR                             mostHzMonitor() const;

        // adds enabled, non-mirror real monitors that aren't in monitors() yet
        void syncActiveMonitors();

      private:
        MONITORID                                  getNextAvailableMonitorID(const std::string& name);

        std::vector<PHLMONITOR>                    m_realMonitors;
        std::vector<PHLMONITOR>                    m_monitors;

        std::unordered_map<std::string, MONITORID> m_monitorIDMap;

        struct {
            CHyprSignalListener monitorAdded;
            CHyprSignalListener monitorRemoved;
            CHyprSignalListener layoutChanged;
        } m_listeners;
    };

    UP<CMonitorStateTracker>& monitorState();
}