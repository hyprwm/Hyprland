#include "WindowLifecycle.hpp"

#include "../desktop/view/window/Window.hpp"
#include "../event/EventBus.hpp"

#include <algorithm>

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
    window->mapWindow();
}

void CWindowLifecycle::unmap(PHLWINDOW window) {
    window->unmapWindow();
}
