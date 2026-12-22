#include "EventForwarder.hpp"
#include "S2.hpp"

#include "../../event/EventBus.hpp"
#include "../../desktop/view/window/Window.hpp"
#include "../../desktop/view/window/WindowMetadata.hpp"
#include "../../workspace/HLWorkspace.hpp"

#include <format>

using namespace IPC::Socket2;

CEventForwarder::CEventForwarder(CSocket2& socket) : m_socket(socket) {
    auto& events = Event::bus()->m_events;

    m_listeners.emplace_back(events.keybinds.submap.listen([this](const std::string& submap) { m_socket.postEvent({.event = "submap", .data = submap}); }));

    m_listeners.emplace_back(events.window.openEarly.listen([this](PHLWINDOW window) {
        m_socket.postEvent(
            {.event = "openwindow", .data = std::format("{:x},{},{},{}", window, window->m_workspace->addressableName(), window->metadata().appID(), window->metadata().title())});
    }));

    m_listeners.emplace_back(events.window.close.listen([this](PHLWINDOW window) { m_socket.postEvent({.event = "closewindow", .data = std::format("{:x}", window)}); }));

    m_listeners.emplace_back(events.window.moveToWorkspace.listen([this](PHLWINDOW window, PHLWORKSPACE workspace) {
        m_socket.postEvent({.event = "movewindow", .data = std::format("{:x},{}", rc<uintptr_t>(window.get()), workspace->addressableName())});
        m_socket.postEvent({.event = "movewindowv2", .data = std::format("{:x},{},{}", rc<uintptr_t>(window.get()), workspace->addressableName(), workspace->displayName())});
    }));

    m_listeners.emplace_back(
        events.window.kill.listen([this](PHLWINDOW window) { m_socket.postEvent({.event = "kill", .data = std::format("{:x}", rc<uintptr_t>(window.get()))}); }));
}
