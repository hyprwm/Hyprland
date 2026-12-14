#include "WindowHistoryTracker.hpp"

#include "../view/window/Window.hpp"
#include "../../event/EventBus.hpp"

using namespace Desktop;
using namespace Desktop::History;

UP<CWindowHistoryTracker>& History::windowTracker() {
    static UP<CWindowHistoryTracker> tracker = makeUnique<CWindowHistoryTracker>();
    return tracker;
}

CWindowHistoryTracker::CWindowHistoryTracker() {
    m_listeners.windowOpenEarly = Event::bus()->m_events.window.openEarly.listen([this](PHLWINDOW pWindow) {
        // add a last track
        m_history.insert(m_history.begin(), pWindow);
    });

    m_listeners.windowActive = Event::bus()->m_events.window.active.listen([this](PHLWINDOW window, uint8_t reason) { track(window); });

    m_listeners.windowClose = Event::bus()->m_events.window.close.listen([this](PHLWINDOW window) { std::erase(m_history, window); });
}

void CWindowHistoryTracker::track(PHLWINDOW w) {
    if (!w)
        return;

    std::erase(m_history, w);
    m_history.emplace_back(w);
}

const std::vector<PHLWINDOWREF>& CWindowHistoryTracker::fullHistory() {
    gc();
    return m_history;
}

std::vector<PHLWINDOWREF> CWindowHistoryTracker::historyForWorkspace(PHLWORKSPACE ws) {
    gc();
    std::vector<PHLWINDOWREF> windows;

    for (const auto& w : m_history) {
        if (w->m_workspace != ws)
            continue;

        windows.emplace_back(w);
    }

    return windows;
}

void CWindowHistoryTracker::gc() {
    std::erase_if(m_history, [](const auto& e) { return !e; });
}
