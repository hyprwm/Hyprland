#include "EventForwarder.hpp"
#include "S2.hpp"

#include "../../event/EventBus.hpp"
#include "../../desktop/view/window/Window.hpp"
#include "../../desktop/view/window/WindowMetadata.hpp"
#include "../../workspace/HLWorkspace.hpp"
#include "../../fullscreen/FullscreenTypes.hpp"
#include "../../desktop/state/FocusState.hpp"
#include "../../output/Monitor.hpp"
#include "../../desktop/view/LayerSurface.hpp"
#include "../../protocols/platform/shell/LayerShell.hpp"

#include <format>

using namespace IPC::Socket2;

static void postActiveWindow(CSocket2& socket, PHLWINDOW window) {
    socket.postEvent({.event = "activewindow", .data = std::format("{},{}", window->metadata().appID(), window->metadata().title())});
    socket.postEvent({.event = "activewindowv2", .data = std::format("{:x}", rc<uintptr_t>(window.get()))});
}

static void postNoActiveWindow(CSocket2& socket) {
    socket.postEvent({.event = "activewindow", .data = ","});
    socket.postEvent({.event = "activewindowv2", .data = ""});
}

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

    m_listeners.emplace_back(events.window.title.listen([this](PHLWINDOW window) {
        m_socket.postEvent({.event = "windowtitle", .data = std::format("{:x}", rc<uintptr_t>(window.get()))});
        m_socket.postEvent({.event = "windowtitlev2", .data = std::format("{:x},{}", rc<uintptr_t>(window.get()), window->metadata().title())});

        if (window == Desktop::focusState()->window())
            postActiveWindow(m_socket, window);
    }));

    m_listeners.emplace_back(
        events.window.urgent.listen([this](PHLWINDOW window) { m_socket.postEvent({.event = "urgent", .data = std::format("{:x}", rc<uintptr_t>(window.get()))}); }));

    m_listeners.emplace_back(events.window.fullscreen.listen([this](PHLWINDOW window, Fullscreen::eFullscreenMode mode) {
        m_socket.postEvent({.event = "fullscreen", .data = std::to_string(sc<int>(mode) != Fullscreen::FSMODE_NONE)});
    }));

    m_listeners.emplace_back(events.window.floating.listen([this](PHLWINDOW window, bool floating) {
        m_socket.postEvent({.event = "changefloatingmode", .data = std::format("{:x},{}", rc<uintptr_t>(window.get()), sc<int>(floating))});
    }));

    m_listeners.emplace_back(events.window.class_.listen([this](PHLWINDOW window) {
        if (window == Desktop::focusState()->window())
            postActiveWindow(m_socket, window);
    }));

    // an unmapping window is emitted as active too, but socket2 reports no active window for it
    m_listeners.emplace_back(events.window.active.listen([this](PHLWINDOW window, Desktop::eFocusReason) {
        if (!window || !window->mapped())
            postNoActiveWindow(m_socket);
        else
            postActiveWindow(m_socket, window);
    }));

    m_listeners.emplace_back(events.input.keyboard.focus.listen([this](SP<CWLSurfaceResource> surface) {
        if (!surface)
            postNoActiveWindow(m_socket);
    }));

    m_listeners.emplace_back(events.monitor.focused.listen([this](PHLMONITOR monitor) {
        const auto WORKSPACE = monitor->m_activeWorkspace;
        m_socket.postEvent({.event = "focusedmon", .data = std::format("{},{}", monitor->m_name, WORKSPACE ? WORKSPACE->addressableName() : "?")});
        m_socket.postEvent({.event = "focusedmonv2", .data = std::format("{},{}", monitor->m_name, WORKSPACE ? WORKSPACE->addressableName() : "")});
    }));

    m_listeners.emplace_back(events.layer.opened.listen([this](PHLLS layer) { m_socket.postEvent({.event = "openlayer", .data = layer->m_namespace}); }));
    m_listeners.emplace_back(events.layer.closed.listen([this](PHLLS layer) { m_socket.postEvent({.event = "closelayer", .data = layer->m_layerSurface->m_layerNamespace}); }));

    m_listeners.emplace_back(events.monitor.added.listen([this](PHLMONITOR monitor) {
        m_socket.postEvent({.event = "monitoradded", .data = monitor->m_name});
        m_socket.postEvent({.event = "monitoraddedv2", .data = std::format("{},{},{}", monitor->m_id, monitor->m_name, monitor->m_shortDescription)});
    }));

    m_listeners.emplace_back(events.monitor.removed.listen([this](PHLMONITOR monitor) {
        m_socket.postEvent({.event = "monitorremoved", .data = monitor->m_name});
        m_socket.postEvent({.event = "monitorremovedv2", .data = std::format("{},{},{}", monitor->m_id, monitor->m_name, monitor->m_shortDescription)});
    }));
}
