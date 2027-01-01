#pragma once

#include "../../SharedDefs.hpp"
#include "../../desktop/DesktopTypes.hpp"
#include "../../config/shared/workspace/WorkspaceRule.hpp"
#include "../../helpers/memory/Memory.hpp"
#include "../../output/MonitorTypes.hpp"

#include <functional>
#include <vector>
#include "../../helpers/memory/ManagerRegistry.hpp"

namespace State::Workspace {
    class CPlacementController : public Core::Manager<> {
      public:
        using FMoveWorkspace = std::function<void(PHLWORKSPACE, PHLMONITOR, bool)>;

        void ensurePersistentWorkspacesPresent(PHLWORKSPACE pWorkspace, const FMoveWorkspace& moveWorkspace) const;
        void ensurePersistentWorkspacesPresent(const std::vector<SP<Config::CWorkspaceRule>>& rules, PHLWORKSPACE pWorkspace, const FMoveWorkspace& moveWorkspace) const;
        void ensureWorkspacesOnAssignedMonitors(const FMoveWorkspace& moveWorkspace) const;
        void moveWorkspaceToMonitor(PHLWORKSPACE, PHLMONITOR, bool noWarpCursor = false, bool carryFocus = true, bool replace = true) const;
        void swapActiveWorkspaces(PHLMONITOR, PHLMONITOR) const;

        // switches the monitor's active (or special) workspace
        void changeWorkspace(PHLMONITOR monitor, const PHLWORKSPACE& pWorkspace, Monitor::eWorkspaceChangeProps flag = Monitor::WORKSPACE_CHANGE_UNKNOWN) const;
        void setSpecialWorkspace(PHLMONITOR monitor, const PHLWORKSPACE& pWorkspace, Monitor::eWorkspaceChangeProps flag = Monitor::WORKSPACE_CHANGE_UNKNOWN) const;
    };

    UP<CPlacementController>& placementController();
}
