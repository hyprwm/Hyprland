#pragma once

#include "../DesktopTypes.hpp"
#include "../../helpers/memory/ManagerRegistry.hpp"

namespace Desktop {
    class CGlobalWindowController : public Core::Manager<> {
      public:
        void updateAllWindowsDecorations() const;
        void updateSuspendedStates() const;
        void moveWindowToWorkspace(PHLWINDOW pWindow, PHLWORKSPACE pWorkspace) const;
    };

    UP<CGlobalWindowController>& globalWindowController();
};