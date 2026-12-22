#include "WindowLifecycle.hpp"

#include "../desktop/view/window/Window.hpp"
#include "../desktop/view/window/WindowMapContext.hpp"
#include "../event/EventBus.hpp"

#include <algorithm>
#include <hyprutils/utils/ScopeGuard.hpp>

using namespace Lifecycle;

UP<CWindowLifecycle>& Lifecycle::windowLifecycle() {
    static UP<CWindowLifecycle> p;
    return p;
}

CWindowLifecycle::CWindowLifecycle() {
    m_listeners.windowCreated = Event::bus()->m_events.window.create.listen([this](PHLWINDOW window) {
        auto& backendEvents = window->backend().m_events;

        m_windows.emplace_back(SWindowListeners{
            .window = window,
            .map    = backendEvents.map.listen([this, ref = PHLWINDOWREF{window}] {
                if (const auto WINDOW = ref.lock())
                    map(WINDOW);
            }),
            .unmap  = backendEvents.unmap.listen([this, ref = PHLWINDOWREF{window}] {
                if (const auto WINDOW = ref.lock())
                    unmap(WINDOW);
            }),
            // a destroyed backend doesn't map or unmap anymore
            .backendDestroyed = backendEvents.destroy.listen([this, ref = PHLWINDOWREF{window}] {
                for (auto& e : m_windows) {
                    if (e.window != ref)
                        continue;

                    e.map.reset();
                    e.unmap.reset();
                }
            }),
        });
    });

    m_listeners.windowDestroyed =
        Event::bus()->m_events.window.destroy.listen([this](PHLWINDOWREF window) { std::erase_if(m_windows, [&window](const auto& e) { return e.window == window; }); });
}

void CWindowLifecycle::map(PHLWINDOW window) {
    window->cancelPendingGeometry();
    window->m_geometryTransactionsBlocked = true;
    const Hyprutils::Utils::CScopeGuard geometryGuard([&window] { window->m_geometryTransactionsBlocked = false; });

    Desktop::View::SWindowMapContext    ctx;
    if (!window->mapResolveMonitor(ctx))
        return;

    window->mapBegin(ctx);
    window->mapApplyWorkspaceToken(ctx);
    window->mapReleaseButtonsAfterLayerFocus();
    window->mapInitialize(ctx);
    window->mapApplyStaticRules(ctx);
    window->mapRestrictRules();
    window->mapMoveToRequestedWorkspace(ctx);
    window->mapMoveToRequestedMonitor(ctx);
    window->mapAnnounce(ctx);
    window->mapInsertIntoLayout(ctx);
    window->mapSetupGeometry();
    window->mapPrepareFocus(ctx);
    window->mapTakeOverFullscreen(ctx);
    window->mapApplyInitialFocus(ctx);
    window->mapApplyInitialFullscreen(ctx);
    window->mapRefreshProperties();
    window->mapRestoreFocusIfSilent(ctx);
    window->mapStartAnimations(ctx);
    window->mapSettleFullscreenAndPointer(ctx);
    window->mapFinish(ctx);
}

void CWindowLifecycle::unmap(PHLWINDOW window) {
    window->unmapWindow();
}
