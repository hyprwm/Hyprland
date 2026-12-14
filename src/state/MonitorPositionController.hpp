#pragma once

#include "../output/IMonitorArrangeable.hpp"
#include "../helpers/memory/Memory.hpp"

#include <span>
#include <vector>
#include "../helpers/memory/ManagerRegistry.hpp"

namespace State {
    class CMonitorPositionController : public Core::Manager<> {
      public:
        void arrange(std::span<const SP<Monitor::IMonitorArrangeable>> monitors, bool xwaylandForceZeroScaling) const;
    };

    UP<CMonitorPositionController>& monitorPositionController();
}
