#include "EventForwarder.hpp"
#include "S2.hpp"

#include "../../event/EventBus.hpp"
#include "../../desktop/view/window/Window.hpp"
#include "../../desktop/view/window/WindowMetadata.hpp"
#include "../../workspace/HLWorkspace.hpp"
#include "../../desktop/types/FullscreenTypes.hpp"
#include "../../desktop/state/FocusState.hpp"
#include "../../output/Monitor.hpp"
#include "../../devices/IKeyboard.hpp"
#include "../../screenshare/ScreenshareManager.hpp"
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

    m_listeners.emplace_back(events.workspace.createdEarly.listen([this](PHLWORKSPACEREF ref) {
        const auto WORKSPACE = ref.lock();
        if (!WORKSPACE)
            return;

        m_socket.postEvent({.event = "createworkspace", .data = WORKSPACE->addressableName()});
        m_socket.postEvent({.event = "createworkspacev2", .data = std::format("{},{}", WORKSPACE->addressableName(), WORKSPACE->displayName())});
    }));

    // emitted from the workspace's destructor, so the ref is valid but can't be locked
    m_listeners.emplace_back(events.workspace.removed.listen([this](PHLWORKSPACEREF ref) {
        if (!ref)
            return;

        m_socket.postEvent({.event = "destroyworkspace", .data = ref->addressableName()});
        m_socket.postEvent({.event = "destroyworkspacev2", .data = std::format("{},{}", ref->addressableName(), ref->displayName())});
    }));

    m_listeners.emplace_back(events.workspace.renamed.listen([this](PHLWORKSPACEREF ref) {
        if (!ref)
            return;

        m_socket.postEvent({.event = "renameworkspace", .data = std::format("{},{}", ref->addressableName(), ref->displayName())});
    }));

    m_listeners.emplace_back(events.workspace.idChanged.listen([this](PHLWORKSPACE workspace, uint32_t oldID) {
        m_socket.postEvent({.event = "changeworkspaceid", .data = std::format("{},{}", oldID, workspace->numberedID().value_or(0))});
    }));

    m_listeners.emplace_back(events.workspace.active.listen([this](PHLWORKSPACE workspace) {
        m_socket.postEvent({.event = "workspace", .data = workspace->addressableName()});
        m_socket.postEvent({.event = "workspacev2", .data = std::format("{},{}", workspace->addressableName(), workspace->displayName())});
    }));

    m_listeners.emplace_back(events.workspace.moveToMonitor.listen([this](PHLWORKSPACE workspace, PHLMONITOR monitor) {
        m_socket.postEvent({.event = "moveworkspace", .data = std::format("{},{}", workspace->addressableName(), monitor->m_name)});
        m_socket.postEvent({.event = "moveworkspacev2", .data = std::format("{},{},{}", workspace->addressableName(), workspace->displayName(), monitor->m_name)});
    }));

    m_listeners.emplace_back(events.input.keyboard.layout.listen(
        [this](SP<IKeyboard> keyboard, const std::string& layout) { m_socket.postEvent({.event = "activelayout", .data = std::format("{},{}", keyboard->m_hlName, layout)}); }));

    m_listeners.emplace_back(events.screenshare.state.listen([this](bool sharing, uint8_t type, const std::string& name) {
        const auto TYPE = sc<Screenshare::eScreenshareType>(type);
        m_socket.postEvent({.event = "screencast", .data = std::format("{},{}", sc<int>(sharing), TYPE)});
        m_socket.postEvent({.event = "screencastv2", .data = std::format("{},{},{}", sc<int>(sharing), TYPE, name)});
    }));

    m_listeners.emplace_back(events.group.toggled.listen(
        [this](PHLWINDOW head, bool grouped) { m_socket.postEvent({.event = "togglegroup", .data = std::format("{},{:x}", sc<int>(grouped), rc<uintptr_t>(head.get()))}); }));
}
