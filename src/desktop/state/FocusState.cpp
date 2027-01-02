#include "FocusState.hpp"
#include "../view/window/WindowFullscreenPolicy.hpp"
#include "../view/window/WindowGroupMembership.hpp"
#include "../view/window/Window.hpp"
#include "../view/window/WindowPresentation.hpp"
#include "../view/Popup.hpp"
#include "../view/WLSurface.hpp"
#include "../../ipc/s2/S2.hpp"
#include "../../input/InputManager.hpp"
#include "../../seat/SeatManager.hpp"
#include "animation/WorkspaceAnimationController.hpp"
#include "../../fullscreen/FullscreenController.hpp"
#include "../../layout/LayoutManager.hpp"
#include "../../layout/target/WindowTarget.hpp"
#include "../../event/EventBus.hpp"
#include "../../workspace/query/Query.hpp"
#include "../../output/Damage.hpp"
#include "../../output/Monitor.hpp"

using namespace Desktop;

UP<CFocusState>& Desktop::focusState() {
    static UP<CFocusState> state = makeUnique<CFocusState>();
    return state;
}

Desktop::CFocusState::CFocusState() = default;

static void activateWindow(PHLWINDOW pWindow, bool activate) {
    if (activate) {
        if (pWindow->backend().isX11())
            pWindow->sendWindowSize(true); // update xwayland output pos

        pWindow->backend().setMinimized(false);

        if (!pWindow->backend().traits().overrideRedirect)
            pWindow->backend().restackToTop();
    }

    pWindow->backend().setActive(activate);

    if (!(pWindow->m_state & Desktop::View::WINDOW_STATE_PINNED))
        pWindow->m_workspace->rememberFocusedWindow(pWindow);
}

struct SFullscreenWorkspaceFocusResult {
    PHLWINDOW overrideFocusWindow = nullptr;
};

static SFullscreenWorkspaceFocusResult onFullscreenWorkspaceFocusWindow(PHLWINDOW pWindow, bool forceFSCycle) {
    const auto FSWINDOW        = Fullscreen::controller()->getFullscreenWindow(pWindow->m_workspace);
    const auto FSMODE_INTERNAL = Fullscreen::controller()->getFullscreenModes(pWindow->m_workspace).internal;
    const auto LAYOUT_HANDLED  = Fullscreen::controller()->layoutManagedFS(FSWINDOW);

    if (pWindow == FSWINDOW)
        return {}; // no conflict

    if (pWindow->isFloating()) {
        // if the window is floating, just bring it to the top
        pWindow->fullscreenPolicy().setAllowedOverFullscreen(true);
        pWindow->updateFullscreenInputState();
        Animation::Workspace::setFullscreenFloatingFade(pWindow, 1.F);
        Monitor::Damage::window(pWindow);
        return {};
    }

    static auto PONFOCUSUNDERFS = CConfigValue<Config::INTEGER>("misc:on_focus_under_fullscreen");

    switch (*PONFOCUSUNDERFS) {
        case 0:
            // focus the fullscreen window instead
            return {.overrideFocusWindow = FSWINDOW};
        case 2:
            // undo fs, unless we force a cycle
            if (!forceFSCycle) {
                Fullscreen::controller()->setFullscreenMode(FSWINDOW, Fullscreen::FSMODE_NONE);
                break;
            }
            [[fallthrough]];
        case 1:
            // replace fullscreen using the layoutHandled mode from prev FS window
            Fullscreen::controller()->setFullscreenMode(FSWINDOW, Fullscreen::FSMODE_NONE);
            Fullscreen::controller()->setFullscreenMode(pWindow, FSMODE_INTERNAL, std::nullopt, LAYOUT_HANDLED);
            break;

        default: LOG(Log::ERR, "Invalid misc:on_focus_under_fullscreen mode: {}", *PONFOCUSUNDERFS); break;
    }

    return {};
}

void CFocusState::fullWindowFocus(PHLWINDOW pWindow, eFocusReason reason, SP<CWLSurfaceResource> surface, bool forceFSCycle) {
    if (pWindow) {
        if (!pWindow->m_workspace)
            return;

        const auto FSWINDOW = Fullscreen::controller()->getFullscreenWindow(pWindow->m_workspace);
        if (FSWINDOW && !Fullscreen::controller()->layoutManagedFS(FSWINDOW)) {
            const auto RESULT = onFullscreenWorkspaceFocusWindow(pWindow, forceFSCycle);
            if (RESULT.overrideFocusWindow)
                pWindow = RESULT.overrideFocusWindow;
        }
    }

    static auto PMODALPARENTBLOCKING = CConfigValue<Config::BOOL>("general:modal_parent_blocking");

    if (*PMODALPARENTBLOCKING && pWindow && !pWindow->backend().isX11() && pWindow->backend().traits().hasModalChild) {
        LOG(Log::DEBUG, "Refusing focus to window shadowed by modal dialog");
        return;
    }

    rawWindowFocus(pWindow, reason, surface);
}

void CFocusState::rawWindowFocus(PHLWINDOW pWindow, eFocusReason reason, SP<CWLSurfaceResource> surface) {
    static auto PFOLLOWMOUSE        = CConfigValue<Config::INTEGER>("input:follow_mouse");
    static auto PSPECIALFALLTHROUGH = CConfigValue<Config::BOOL>("input:special_fallthrough");

    if (pWindow == m_focusWindow && surface == m_focusSurface && m_focusSurface)
        return;

    if (!pWindow || !pWindow->priorityFocus()) {
        if (SessionLock::mgr()->isSessionLocked()) {
            LOG(Log::DEBUG, "Refusing a keyboard focus to a window because of a sessionlock");
            return;
        }

        if (Input::mgr()->hasExclusiveKeyboardLayer()) {
            LOG(Log::DEBUG, "Refusing a keyboard focus to a window because of an exclusive ls");
            return;
        }
    }

    if (pWindow && pWindow->backend().isX11()) {
        const auto TRAITS = pWindow->backend().traits();
        if (TRAITS.overrideRedirect && !TRAITS.wantsFocus)
            return;
    }

    // m_target on purpose, this avoids the group
    if (pWindow)
        Layout::mgr()->bringTargetToTop(pWindow->windowTarget());

    auto constraintGuard = Input::mgr()->pointerConstraints().suspend();

    if (!pWindow || !validMapped(pWindow)) {

        if (m_focusWindow.expired() && !pWindow)
            return;

        const auto PLASTWINDOW = m_focusWindow.lock();
        m_focusWindow.reset();

        if (PLASTWINDOW && PLASTWINDOW->mapped()) {
            PLASTWINDOW->m_ruleApplicator->propertiesChanged(Rule::RULE_PROP_FOCUS);
            PLASTWINDOW->presentation().refreshValues();

            activateWindow(PLASTWINDOW, false);
        }

        Seat::mgr()->setKeyboardFocus(nullptr);

        IPC::Socket2::sock()->postEvent({"activewindow", ","});
        IPC::Socket2::sock()->postEvent({"activewindowv2", ""});

        Event::bus()->m_events.window.active.emit(nullptr, reason);

        m_focusSurface.reset();

        Input::mgr()->recheckIdleInhibitorStatus();
        return;
    }

    if (pWindow->m_ruleApplicator->noFocus().valueOrDefault()) {
        LOG(Log::DEBUG, "Ignoring focus to nofocus window!");
        return;
    }

    if (m_focusWindow.lock() == pWindow && Seat::mgr()->state().keyboardFocus == surface && Seat::mgr()->state().keyboardFocus)
        return;

    const auto PMONITOR = pWindow->m_monitor.lock();

    // focus can be dispatched before the focused monitor changes, follow the window's own monitor
    if ((pWindow->m_state & Desktop::View::WINDOW_STATE_PINNED) && PMONITOR && PMONITOR->m_activeWorkspace)
        pWindow->m_workspace = PMONITOR->m_activeWorkspace;

    if (pWindow->m_workspace && !pWindow->m_workspace->visible()) {
        const auto PWORKSPACE                          = pWindow->m_workspace;
        const bool NEW_WORKSPACE_FOCUSED_WINDOW_CHANGE = PWORKSPACE->getLastFocusedWindow() != pWindow;
        // This is to fix incorrect feedback on the focus history.
        PWORKSPACE->rememberFocusedWindow(pWindow);
        if (PWORKSPACE->type() == Workspace::eWorkspaceType::SPECIAL)
            m_focusMonitor->changeWorkspace(PWORKSPACE,
                                            NEW_WORKSPACE_FOCUSED_WINDOW_CHANGE ? static_cast<Monitor::eWorkspaceChangeProps>(Monitor::WORKSPACE_CHANGE_WINDOW_FOCUS_CHANGE |
                                                                                                                              Monitor::WORKSPACE_CHANGE_NO_MOUSE_MOVE) :
                                                                                  Monitor::WORKSPACE_CHANGE_NO_MOUSE_MOVE); // if special ws, open on current monitor
        else if (PMONITOR)
            PMONITOR->changeWorkspace(PWORKSPACE,
                                      NEW_WORKSPACE_FOCUSED_WINDOW_CHANGE ?
                                          static_cast<Monitor::eWorkspaceChangeProps>(Monitor::WORKSPACE_CHANGE_WINDOW_FOCUS_CHANGE | Monitor::WORKSPACE_CHANGE_NO_MOUSE_MOVE) :
                                          Monitor::WORKSPACE_CHANGE_NO_MOUSE_MOVE);
        // changeworkspace already calls focusWindow
        return;
    }

    if (PMONITOR && !(pWindow->m_state & Desktop::View::WINDOW_STATE_PINNED))
        rawMonitorFocus(PMONITOR);

    const auto PLASTWINDOW = m_focusWindow.lock();
    m_focusWindow          = pWindow;
    pWindow->m_workspace->rememberFocusedWindow(pWindow);

    /* If special fallthrough is enabled, this behavior will be disabled, as I have no better idea of nicely tracking which
       window focuses are "via keybinds" and which ones aren't. */
    if (PMONITOR && PMONITOR->m_activeSpecialWorkspace && PMONITOR->m_activeSpecialWorkspace != pWindow->m_workspace && !(pWindow->m_state & Desktop::View::WINDOW_STATE_PINNED) &&
        !*PSPECIALFALLTHROUGH)
        PMONITOR->setSpecialWorkspace(nullptr);

    // we need to make the PLASTWINDOW not equal to m_pLastWindow so that RENDERDATA is correct for an unfocused window
    if (PLASTWINDOW && PLASTWINDOW->mapped()) {
        PLASTWINDOW->m_ruleApplicator->propertiesChanged(Rule::RULE_PROP_FOCUS);
        PLASTWINDOW->presentation().refreshValues();

        if (!pWindow->backend().isX11() || !pWindow->backend().traits().overrideRedirect)
            activateWindow(PLASTWINDOW, false);
    }

    const auto PWINDOWSURFACE = surface ? surface : pWindow->wlSurface()->resource();
    rawSurfaceFocus(PWINDOWSURFACE, pWindow);

    activateWindow(pWindow, true);

    pWindow->m_ruleApplicator->propertiesChanged(Rule::RULE_PROP_FOCUS);
    pWindow->presentation().onFocusAnimUpdate();
    pWindow->presentation().refreshValues();

    if (pWindow->m_hints & Desktop::View::WINDOW_HINT_URGENT)
        pWindow->m_hints &= ~Desktop::View::WINDOW_HINT_URGENT;

    // Send an event
    IPC::Socket2::sock()->postEvent({.event = "activewindow", .data = std::format("{},{}", pWindow->metadata().appID(), pWindow->metadata().title())});
    IPC::Socket2::sock()->postEvent({.event = "activewindowv2", .data = std::format("{:x}", rc<uintptr_t>(pWindow.get()))});

    Event::bus()->m_events.window.active.emit(pWindow, reason);

    Input::mgr()->recheckIdleInhibitorStatus();

    if (*PFOLLOWMOUSE == 0)
        Input::mgr()->sendMotionEventsToFocused();

    if (pWindow->grouping().group())
        pWindow->deactivateGroupMembers();
}

static bool belongsToSameWindow(SP<Desktop::View::CWLSurface> prevSurface, SP<CWLSurfaceResource> nextSurface) {
    if (!prevSurface || !nextSurface)
        return false;

    const auto PREV_WINDOW = Desktop::View::CWindow::fromView(prevSurface->view());
    if (!PREV_WINDOW)
        return false;

    const auto NEXT_HLSURFACE = Desktop::View::CWLSurface::fromResource(nextSurface);
    if (!NEXT_HLSURFACE)
        return false;

    if (Desktop::View::CWindow::fromView(NEXT_HLSURFACE->view()) == PREV_WINDOW)
        return true;

    if (const auto POPUP = Desktop::View::CPopup::fromView(NEXT_HLSURFACE->view()))
        return POPUP->windowOwner() == PREV_WINDOW;

    return false;
}

void CFocusState::rawSurfaceFocus(SP<CWLSurfaceResource> pSurface, PHLWINDOW pWindowOwner) {
    if (Seat::mgr()->state().keyboardFocus == pSurface || (pWindowOwner && Seat::mgr()->state().keyboardFocus == pWindowOwner->wlSurface()->resource()))
        return; // Don't focus when already focused on this.

    if (SessionLock::mgr()->isSessionLocked() && pSurface && !SessionLock::mgr()->isSurfaceSessionLock(pSurface))
        return;

    if (Seat::mgr()->m_seatGrab && !Seat::mgr()->m_seatGrab->accepts(pSurface)) {
        LOG(Log::DEBUG, "surface {:x} won't receive kb focus because grab rejected it", rc<uintptr_t>(pSurface.get()));
        return;
    }

    auto constraintGuard = Input::mgr()->pointerConstraints().suspend();

    // Unfocus last surface if should
    if (const auto HLSURFACE = Desktop::View::CWLSurface::fromResource(m_focusSurface.lock()); HLSURFACE && !pWindowOwner && !belongsToSameWindow(HLSURFACE, pSurface))
        HLSURFACE->activate(false);

    if (!pSurface) {
        Seat::mgr()->setKeyboardFocus(nullptr);
        IPC::Socket2::sock()->postEvent({.event = "activewindow", .data = ","});
        IPC::Socket2::sock()->postEvent({.event = "activewindowv2", .data = ""});
        Event::bus()->m_events.input.keyboard.focus.emit(nullptr);
        m_focusSurface.reset();
        return;
    }

    if (Seat::mgr()->m_keyboard)
        Seat::mgr()->setKeyboardFocus(pSurface);

    if (pWindowOwner)
        LOG(Log::DEBUG, "Set keyboard focus to surface {:x}, with {}", rc<uintptr_t>(pSurface.get()), pWindowOwner);
    else
        LOG(Log::DEBUG, "Set keyboard focus to surface {:x}", rc<uintptr_t>(pSurface.get()));

    if (const auto HLSURFACE = Desktop::View::CWLSurface::fromResource(pSurface))
        HLSURFACE->activate(true);

    m_focusSurface = pSurface;

    Event::bus()->m_events.input.keyboard.focus.emit(pSurface);
}

void CFocusState::rawMonitorFocus(PHLMONITOR pMonitor) {
    if (m_focusMonitor == pMonitor)
        return;

    if (!pMonitor) {
        m_focusMonitor.reset();
        return;
    }

    const auto PWORKSPACE = pMonitor->m_activeWorkspace;

    const auto WORKSPACE_ADDRESS = PWORKSPACE ? PWORKSPACE->addressableName() : "";
    const auto WORKSPACE_NAME    = PWORKSPACE ? PWORKSPACE->addressableName() : "?";

    IPC::Socket2::sock()->postEvent({.event = "focusedmon", .data = std::format("{},{}", pMonitor->m_name, WORKSPACE_NAME)});
    IPC::Socket2::sock()->postEvent({.event = "focusedmonv2", .data = std::format("{},{}", pMonitor->m_name, WORKSPACE_ADDRESS)});

    Event::bus()->m_events.monitor.focused.emit(pMonitor);
    m_focusMonitor = pMonitor;
}

SP<CWLSurfaceResource> CFocusState::surface() {
    return m_focusSurface.lock();
}

PHLWINDOW CFocusState::window() {
    return m_focusWindow.lock();
}

PHLMONITOR CFocusState::monitor() {
    return m_focusMonitor.lock();
}

void CFocusState::resetWindowFocus() {
    m_focusWindow.reset();
    m_focusSurface.reset();
}

void CFocusState::resetSurfaceFocus() {
    m_focusSurface.reset();
}

bool CFocusState::isWindowActive(PHLWINDOW pWindow) const {
    const auto FOCUSWINDOW  = m_focusWindow.lock();
    const auto FOCUSSURFACE = m_focusSurface.lock();

    if (!FOCUSWINDOW && !FOCUSSURFACE)
        return false;

    if (!pWindow || !pWindow->mapped())
        return false;

    const auto PSURFACE = pWindow->wlSurface()->resource();

    return PSURFACE == FOCUSSURFACE || pWindow == FOCUSWINDOW;
}

bool Desktop::isHardInputFocusReason(eFocusReason r) {

    static const auto PFOLLOW_FOCUS = CConfigValue<Config::INTEGER>("scrolling:follow_focus");

    // clang-format off
    return r == FOCUS_REASON_NEW_WINDOW ||
           r == FOCUS_REASON_KEYBIND ||
           r == FOCUS_REASON_GHOSTS ||
           r == FOCUS_REASON_DESKTOP_STATE_CHANGE ||
           r == FOCUS_REASON_UNMAP_WINDOW_TILING ||
           r & FOCUS_REASON_SWITCH_TO_WINDOW_HARD ||
           ((*PFOLLOW_FOCUS == 1) ? (r == FOCUS_REASON_CLICK_UP) : false) ||
           // if follow_focus != 0, focuswindow always moves scrolling view
           // if follow_focus != 0, change in a group's current window state always moves scrolling view
           // if follow_focus != 0, moving a window into group via the corresponding dispatches `moveintogroup`, `movewindoworgroup` always moves scrolling view
           // if follow_focus != 0, moving focus via dispatches that cause switching to a specific window via calling switchToWindow(), such as movefocus, cyclenext, focuscurrentor(last/urgent); always moves scrolling view
           ((*PFOLLOW_FOCUS) && (
             r == FOCUS_REASON_DISPATCH_FOCUSWINDOW ||
             r == FOCUS_REASON_GROUP_CURRENT_WINDOW_CHANGE ||
             r == FOCUS_REASON_DISPATCH_MOVEWINDOWINTOGROUP ||
             r == FOCUS_REASON_SWITCH_TO_WINDOW_SOFT
           ));
    // clang-format on
}
