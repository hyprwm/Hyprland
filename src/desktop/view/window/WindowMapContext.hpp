#pragma once

#include <optional>
#include <string>

#include "WindowBackend.hpp"
#include "../../DesktopTypes.hpp"
#include "../../types/FullscreenTypes.hpp"
#include "../../../state/workspace/Target.hpp"
#include "../../../macros.hpp"
#include "../../../SharedDefs.hpp"

namespace Desktop::View {
    // What mapping a window decides along the way, shared between the map steps.
    struct SWindowMapContext {
        PHLMONITOR                                 monitor;
        PHLWORKSPACE                               workspace;
        SBackendTraits                             traits;

        std::string                                requestedWorkspace;
        std::optional<State::Workspace::STarget>   requestedWorkspaceTarget;
        bool                                       workspaceSilent = false;
        bool                                       monitorSilent   = false;

        std::optional<Fullscreen::eFullscreenMode> requestedInternalFSMode;
        std::optional<Fullscreen::eFullscreenMode> requestedClientFSMode;
        std::optional<Fullscreen::SFullscreenMode> requestedFSState;
        MONITORID                                  requestedFSMonitor = MONITOR_INVALID;

        PHLWINDOW                                  focusedBefore;
        PHLWINDOW                                  forceFocus;
    };
}
