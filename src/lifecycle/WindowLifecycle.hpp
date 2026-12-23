#pragma once

#include <vector>

#include "../helpers/memory/Memory.hpp"
#include "../helpers/memory/ManagerRegistry.hpp"
#include "../helpers/signal/Signal.hpp"
#include "../desktop/DesktopTypes.hpp"

namespace Event {
    class CEventBus;
}

namespace Lifecycle {
    // Runs mapping and unmapping a window, across the modules involved.
    class CWindowLifecycle : public Core::Manager<Event::CEventBus> {
      public:
        CWindowLifecycle();

        void map(PHLWINDOW window);
        void unmap(PHLWINDOW window);
        void destroy(PHLWINDOW window);

      private:
        struct SMapContext;
        struct SUnmapContext;

        // map steps, in order
        bool mapResolveMonitor(PHLWINDOW window, SMapContext& ctx);
        void mapBegin(PHLWINDOW window, SMapContext& ctx);
        void mapApplyWorkspaceToken(PHLWINDOW window, SMapContext& ctx);
        void mapReleaseButtonsAfterLayerFocus();
        void mapInitialize(PHLWINDOW window, SMapContext& ctx);
        void mapApplyStaticRules(PHLWINDOW window, SMapContext& ctx);
        // run by mapApplyStaticRules, once per rule pass
        void mapApplyPlacementRules(PHLWINDOW window, SMapContext& ctx);
        void mapApplyWindowRules(PHLWINDOW window, SMapContext& ctx);
        void mapRestrictRules(PHLWINDOW window);
        void mapMoveToRequestedWorkspace(PHLWINDOW window, SMapContext& ctx);
        void mapMoveToRequestedMonitor(PHLWINDOW window, SMapContext& ctx);
        void mapAnnounce(PHLWINDOW window, SMapContext& ctx);
        void mapInsertIntoLayout(PHLWINDOW window, SMapContext& ctx);
        void mapSetupGeometry(PHLWINDOW window);
        void mapPrepareFocus(PHLWINDOW window, SMapContext& ctx);
        void mapTakeOverFullscreen(PHLWINDOW window, SMapContext& ctx);
        void mapApplyInitialFocus(PHLWINDOW window, SMapContext& ctx);
        void mapApplyInitialFullscreen(PHLWINDOW window, SMapContext& ctx);
        void mapRefreshProperties(PHLWINDOW window);
        void mapRestoreFocusIfSilent(PHLWINDOW window, SMapContext& ctx);
        void mapStartAnimations(PHLWINDOW window, SMapContext& ctx);
        void mapSettleFullscreenAndPointer(PHLWINDOW window, SMapContext& ctx);
        void mapFinish(PHLWINDOW window, SMapContext& ctx);

        // unmap steps, in order
        void unmapCaptureState(PHLWINDOW window, SUnmapContext& ctx);
        bool unmapBegin(PHLWINDOW window, SUnmapContext& ctx);
        void unmapRememberFloatingSize(PHLWINDOW window, SUnmapContext& ctx);
        void unmapExitFullscreen(PHLWINDOW window, SUnmapContext& ctx);
        void unmapTakeCloseSnapshots(PHLWINDOW window, SUnmapContext& ctx);
        void unmapReleaseFocus(PHLWINDOW window, SUnmapContext& ctx);
        void unmapRemoveFromLayout(PHLWINDOW window);
        void unmapMarkUnmapped(PHLWINDOW window);
        void unmapRefocus(PHLWINDOW window, SUnmapContext& ctx);
        void unmapAnimateOut(PHLWINDOW window, SUnmapContext& ctx);
        void unmapRecheckIdleInhibitors();
        void unmapFinish(PHLWINDOW window);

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
