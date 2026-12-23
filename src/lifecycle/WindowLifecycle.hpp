#pragma once

#include <vector>

#include "../helpers/memory/Memory.hpp"
#include "../helpers/memory/ManagerRegistry.hpp"
#include "../helpers/signal/Signal.hpp"
#include "../desktop/DesktopTypes.hpp"

namespace Event {
    class CEventBus;
}

namespace Desktop::View {
    struct SWindowMapContext;
    struct SWindowUnmapContext;
}

namespace Lifecycle {
    // Runs mapping and unmapping a window, across the modules involved.
    class CWindowLifecycle : public Core::Manager<Event::CEventBus> {
      public:
        CWindowLifecycle();

        void map(PHLWINDOW window);
        void unmap(PHLWINDOW window);

      private:
        bool unmapBegin(PHLWINDOW window, Desktop::View::SWindowUnmapContext& ctx);
        void unmapRememberFloatingSize(PHLWINDOW window, Desktop::View::SWindowUnmapContext& ctx);
        void unmapTakeCloseSnapshots(PHLWINDOW window, Desktop::View::SWindowUnmapContext& ctx);
        void unmapMarkUnmapped(PHLWINDOW window);
        void unmapAnimateOut(PHLWINDOW window, Desktop::View::SWindowUnmapContext& ctx);
        void unmapFinish(PHLWINDOW window);

        void mapBegin(PHLWINDOW window, Desktop::View::SWindowMapContext& ctx);
        void mapInitialize(PHLWINDOW window, Desktop::View::SWindowMapContext& ctx);
        void mapApplyWindowRules(PHLWINDOW window, Desktop::View::SWindowMapContext& ctx);
        void mapRestrictRules(PHLWINDOW window);
        void mapAnnounce(PHLWINDOW window, Desktop::View::SWindowMapContext& ctx);
        void mapSetupGeometry(PHLWINDOW window);
        void mapRefreshProperties(PHLWINDOW window);
        void mapStartAnimations(PHLWINDOW window, Desktop::View::SWindowMapContext& ctx);
        void mapFinish(PHLWINDOW window, Desktop::View::SWindowMapContext& ctx);

        void unmapCaptureState(PHLWINDOW window, Desktop::View::SWindowUnmapContext& ctx);
        void unmapExitFullscreen(PHLWINDOW window, Desktop::View::SWindowUnmapContext& ctx);
        void unmapReleaseFocus(PHLWINDOW window, Desktop::View::SWindowUnmapContext& ctx);
        void unmapRemoveFromLayout(PHLWINDOW window);
        void unmapRefocus(PHLWINDOW window, Desktop::View::SWindowUnmapContext& ctx);
        void unmapRecheckIdleInhibitors(PHLWINDOW window);

        void mapReleaseButtonsAfterLayerFocus();
        void mapPrepareFocus(PHLWINDOW window, Desktop::View::SWindowMapContext& ctx);
        void mapApplyInitialFocus(PHLWINDOW window, Desktop::View::SWindowMapContext& ctx);
        void mapRestoreFocusIfSilent(PHLWINDOW window, Desktop::View::SWindowMapContext& ctx);

        void mapTakeOverFullscreen(PHLWINDOW window, Desktop::View::SWindowMapContext& ctx);
        void mapApplyInitialFullscreen(PHLWINDOW window, Desktop::View::SWindowMapContext& ctx);
        void mapSettleFullscreenAndPointer(PHLWINDOW window, Desktop::View::SWindowMapContext& ctx);

        void mapInsertIntoLayout(PHLWINDOW window, Desktop::View::SWindowMapContext& ctx);

        bool mapResolveMonitor(PHLWINDOW window, Desktop::View::SWindowMapContext& ctx);
        void mapApplyWorkspaceToken(PHLWINDOW window, Desktop::View::SWindowMapContext& ctx);
        void mapApplyStaticRules(PHLWINDOW window, Desktop::View::SWindowMapContext& ctx);
        void mapApplyPlacementRules(PHLWINDOW window, Desktop::View::SWindowMapContext& ctx);
        void mapMoveToRequestedWorkspace(PHLWINDOW window, Desktop::View::SWindowMapContext& ctx);
        void mapMoveToRequestedMonitor(PHLWINDOW window, Desktop::View::SWindowMapContext& ctx);

        struct SWindowListeners {
            PHLWINDOWREF        window;
            CHyprSignalListener map;
            CHyprSignalListener unmap;
            CHyprSignalListener backendDestroyed;
        };

        std::vector<SWindowListeners> m_windows;

        struct {
            CHyprSignalListener windowCreated;
            CHyprSignalListener windowDestroyed;
        } m_listeners;
    };

    UP<CWindowLifecycle>& windowLifecycle();
}
