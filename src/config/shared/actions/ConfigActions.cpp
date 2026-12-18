#include "ConfigActions.hpp"
#include "../parserUtils/ParserUtils.hpp"
#include "../rounding/Rounding.hpp"
#include "../../ConfigManager.hpp"
#include "../../../desktop/state/FocusState.hpp"
#include "../../../desktop/state/GlobalWindowController.hpp"
#include "../../../desktop/state/WindowState.hpp"
#include "../../../desktop/view/window/Window.hpp"
#include "../../../desktop/view/window/WindowGroupMembership.hpp"
#include "../../../desktop/view/window/WindowPresentation.hpp"
#include "../../../desktop/view/window/WindowStateTracker.hpp"
#include "../../../desktop/view/window/WindowSwallowController.hpp"
#include "../../../desktop/view/Group.hpp"
#include "../../../desktop/history/WindowHistoryTracker.hpp"
#include "../../../desktop/history/WorkspaceHistoryTracker.hpp"
#include "../../../Compositor.hpp"
#include "../../../seat/SeatManager.hpp"
#include "../../../pointer/PointerManager.hpp"
#include "../../../pointer/PointerController.hpp"
#include "../../../ipc/s2/S2.hpp"
#include "../../../keybinds/Manager.hpp"
#include "../../../input/InputManager.hpp"
#include "../../../fullscreen/FullscreenController.hpp"
#include "../../../eventLoop/EventLoopManager.hpp"
#include "../../../layout/LayoutManager.hpp"
#include "../../../layout/space/Space.hpp"
#include "../../../layout/target/Target.hpp"
#include "../../../render/Renderer.hpp"
#include "../../../config/ConfigValue.hpp"
#include "../../../config/shared/monitor/MonitorRuleManager.hpp"
#include "../../../protocols/IdleNotify.hpp"
#include "../../../protocols/GlobalShortcuts.hpp"
#include "../../../protocols/InputCapture.hpp"
#include "../../../event/EventBus.hpp"
#include "../../../helpers/MiscFunctions.hpp"
#include "../../../layout/algorithm/Algorithm.hpp"
#include "../../../layout/algorithm/tiled/master/MasterAlgorithm.hpp"
#include "../../../layout/algorithm/tiled/monocle/MonocleAlgorithm.hpp"
#include "../../../state/MonitorState.hpp"
#include "../../../state/workspace/PlacementController.hpp"
#include "../../../state/workspace/State.hpp"
#include "../../../state/workspace/Resolver.hpp"
#include "../../../helpers/math/Expression.hpp"

#include <numbers>
#include <utility>
#include <type_traits>

using namespace Config;
using namespace Config::Actions;

UP<CActionState>& Actions::state() {
    static UP<CActionState> p;
    return p;
}

static PHLWINDOW xtract(std::optional<PHLWINDOW> window) {
    return window.value_or(Desktop::focusState()->window());
}

static void updateRelativeCursorCoords() {
    static auto PNOWARPS = CConfigValue<Config::BOOL>("cursor:no_warps");

    if (*PNOWARPS)
        return;

    if (Desktop::focusState()->window())
        Desktop::focusState()->window()->m_relativeCursorCoordsOnLastWarp = Input::mgr()->getMouseCoordsInternal() - Desktop::focusState()->window()->layoutBox().pos();
}

static void switchToWindow(PHLWINDOW PWINDOWTOCHANGETO, bool forceFSCycle = false) {
    static auto PFOLLOWMOUSE = CConfigValue<Config::INTEGER>("input:follow_mouse");
    static auto PNOWARPS     = CConfigValue<Config::BOOL>("cursor:no_warps");

    const auto  PLASTWINDOW = Desktop::focusState()->window();

    if (PWINDOWTOCHANGETO == PLASTWINDOW || !PWINDOWTOCHANGETO)
        return;

    auto constraintGuard = Input::mgr()->pointerConstraints().suspend();

    if (PLASTWINDOW && PLASTWINDOW->m_workspace == PWINDOWTOCHANGETO->m_workspace &&
        (Fullscreen::controller()->isFullscreen(PLASTWINDOW) && !Fullscreen::controller()->layoutManagedFS(PLASTWINDOW)))
        Desktop::focusState()->fullWindowFocus(PWINDOWTOCHANGETO, Desktop::FOCUS_REASON_SWITCH_TO_WINDOW_HARD, nullptr, forceFSCycle);
    else {
        updateRelativeCursorCoords();
        Desktop::focusState()->fullWindowFocus(PWINDOWTOCHANGETO, Desktop::FOCUS_REASON_SWITCH_TO_WINDOW_SOFT, nullptr, forceFSCycle);
        PWINDOWTOCHANGETO->warpCursor();

        if (*PNOWARPS == 0 || *PFOLLOWMOUSE < 2) {
            Input::mgr()->m_forcedFocus = PWINDOWTOCHANGETO;
            Input::mgr()->simulateMouseMovement();
            Input::mgr()->m_forcedFocus.reset();
        }

        if (PLASTWINDOW && PLASTWINDOW->m_monitor != PWINDOWTOCHANGETO->m_monitor) {
            const auto PNEWMON = PWINDOWTOCHANGETO->m_monitor.lock();
            Desktop::focusState()->rawMonitorFocus(PNEWMON);
        }
    }
}

// TODO: This fucntion should probably just find a workspace and call `Actions::changeWorkspace`.
// Can be refactored after #15649 is resolved.
static bool tryMoveFocusToMonitor(PHLMONITOR monitor) {
    if (!monitor)
        return false;

    const auto LASTMONITOR = Desktop::focusState()->monitor();
    if (!LASTMONITOR || LASTMONITOR == monitor)
        return false;

    static auto PFOLLOWMOUSE = CConfigValue<Config::INTEGER>("input:follow_mouse");
    static auto PNOWARPS     = CConfigValue<Config::BOOL>("cursor:no_warps");

    auto        constraintGuard = Input::mgr()->pointerConstraints().suspend();

    const auto  PNEWMAINWORKSPACE = monitor->m_activeWorkspace;
    const auto  PNEWWORKSPACE     = monitor->m_activeSpecialWorkspace ? monitor->m_activeSpecialWorkspace : PNEWMAINWORKSPACE;
    auto        PNEWWINDOW        = PNEWWORKSPACE->getFocusCandidate();

    if (PNEWWINDOW) {
        updateRelativeCursorCoords();
        Desktop::focusState()->fullWindowFocus(PNEWWINDOW, Desktop::FOCUS_REASON_KEYBIND);
        PNEWWINDOW->warpCursor();

        if (*PNOWARPS == 0 || *PFOLLOWMOUSE < 2) {
            Input::mgr()->m_forcedFocus = PNEWWINDOW;
            Input::mgr()->simulateMouseMovement();
            Input::mgr()->m_forcedFocus.reset();
        }
    } else {
        Desktop::focusState()->rawWindowFocus(nullptr, Desktop::FOCUS_REASON_KEYBIND);
        Pointer::pointerController()->warpTo(monitor->middle());
    }
    Desktop::focusState()->rawMonitorFocus(monitor);

    return true;
}

static std::string dirToString(Math::eDirection dir) {
    switch (dir) {
        case Math::DIRECTION_LEFT: return "l";
        case Math::DIRECTION_RIGHT: return "r";
        case Math::DIRECTION_UP: return "u";
        case Math::DIRECTION_DOWN: return "d";
        default: return "";
    }
}

static PHLWORKSPACE findOrCreateWorkspace(const State::Workspace::STarget target, bool isEmpty) {
    return State::Workspace::state()->findOrCreate(target, Desktop::focusState()->monitor(), isEmpty);
}

static PHLWORKSPACE findOrCreateWorkspace(const std::string& args, bool isEmpty) {
    const auto TARGET = State::Workspace::resolver()->getWorkspaceTargetFromString(args);
    return findOrCreateWorkspace(TARGET, isEmpty);
}

static PHLWORKSPACE resolveWorkspaceForChange(const std::string& args) {
    static auto PBACKANDFORTH = CConfigValue<Config::INTEGER>("binds:workspace_back_and_forth");

    const auto  PMONITOR = Desktop::focusState()->monitor();
    if (!PMONITOR)
        return nullptr;

    // check before creating anything, a created workspace would be thrown away
    const auto PCURRENTWORKSPACE = PMONITOR->m_activeWorkspace;
    if (!PCURRENTWORKSPACE)
        return nullptr;

    auto ws = findOrCreateWorkspace(args, true);
    if (!ws)
        return nullptr;

    // back_and_forth: if switching to current workspace, go to previous
    if (ws == PCURRENTWORKSPACE && *PBACKANDFORTH) {
        const auto PREVIOUS = *PBACKANDFORTH == 2 ? Desktop::History::workspaceTracker()->previousWorkspace(PCURRENTWORKSPACE, PMONITOR) :
                                                    Desktop::History::workspaceTracker()->previousWorkspace(PCURRENTWORKSPACE);

        auto       pPrevWorkspace = findOrCreateWorkspace(PREVIOUS.target, true);
        if (!pPrevWorkspace)
            return ws;

        return pPrevWorkspace;
    }

    return ws;
}

ActionResult Actions::closeWindow(std::optional<PHLWINDOW> w) {
    auto window = xtract(w);
    if (!window)
        return {};

    if (window->m_closeableSince > Time::steadyNow())
        return actionError("can't close window, it's not closeable yet (noclosefor)", eActionErrorLevel::WARNING, eActionErrorCode::INVALID_STATE);

    window->sendClose();

    return {};
}

ActionResult Actions::killWindow(std::optional<PHLWINDOW> w) {
    auto window = xtract(w);
    if (!window)
        return {};

    kill(window->backend().pid(), SIGKILL);

    return {};
}

ActionResult Actions::signalWindow(int sig, std::optional<PHLWINDOW> w) {
    auto window = xtract(w);
    if (!window)
        return {};

    if (sig < 1 || sig > 31)
        return std::unexpected(std::format("Invalid signal number {}", sig));

    kill(window->backend().pid(), sig);

    return {};
}

ActionResult Actions::floatWindow(eTogglableAction action, std::optional<PHLWINDOW> w) {
    auto window = xtract(w);
    if (!window)
        return {};

    bool wantFloat = false;
    switch (action) {
        case TOGGLE_ACTION_TOGGLE: wantFloat = !window->isFloating(); break;
        case TOGGLE_ACTION_ENABLE: wantFloat = true; break;
        case TOGGLE_ACTION_DISABLE: wantFloat = false; break;
    }

    if (wantFloat == window->isFloating())
        return {};

    if (Layout::mgr()->dragController()->target())
        Layout::mgr()->endDragTarget();

    Layout::mgr()->changeFloatingMode(window->layoutTarget());

    if (window->isFloating())
        Desktop::windowState()->raise(window);

    if (window->m_workspace) {
        window->m_workspace->updateWindows();
        window->m_workspace->updateWindowData();
    }

    Desktop::globalWindowController()->updateAllWindowsDecorations();

    return {};
}

ActionResult Actions::pseudoWindow(eTogglableAction action, std::optional<PHLWINDOW> w) {
    auto window = xtract(w);
    if (!window)
        return {};

    bool wantPseudo = false;
    switch (action) {
        case TOGGLE_ACTION_TOGGLE: wantPseudo = !window->layoutTarget()->isPseudo(); break;
        case TOGGLE_ACTION_ENABLE: wantPseudo = true; break;
        case TOGGLE_ACTION_DISABLE: wantPseudo = false; break;
    }

    window->layoutTarget()->setPseudo(wantPseudo);

    return {};
}

ActionResult Actions::pinWindow(eTogglableAction action, std::optional<PHLWINDOW> w) {
    auto window = xtract(w);
    if (!window)
        return {};

    if (!window->isFloating() || Fullscreen::controller()->isFullscreen(window))
        return actionError("Window does not qualify to be pinned", eActionErrorLevel::WARNING, eActionErrorCode::INVALID_STATE);

    const bool PINNED  = sc<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED);
    bool       wantPin = false;
    switch (action) {
        case TOGGLE_ACTION_TOGGLE: wantPin = !PINNED; break;
        case TOGGLE_ACTION_ENABLE: wantPin = true; break;
        case TOGGLE_ACTION_DISABLE: wantPin = false; break;
    }

    if (wantPin == PINNED)
        return {};

    const auto PMONITOR = window->m_monitor.lock();
    if (!PMONITOR)
        return actionError("Window has no monitor", eActionErrorLevel::WARNING, eActionErrorCode::INVALID_STATE);

    const auto TARGETWORKSPACE = PMONITOR->getCurrentWorkspace();
    if (!TARGETWORKSPACE || !TARGETWORKSPACE->space())
        return actionError("Monitor has no active workspace", eActionErrorLevel::WARNING, eActionErrorCode::INVALID_STATE);

    const auto LAYOUTTARGET = window->layoutTarget();
    if (!LAYOUTTARGET)
        return actionError("Window has no layout target", eActionErrorLevel::WARNING, eActionErrorCode::INVALID_STATE);

    if (wantPin)
        window->m_state |= Desktop::View::WINDOW_STATE_PINNED;
    else
        window->m_state &= ~Desktop::View::WINDOW_STATE_PINNED;
    window->stateTracker().scheduleUpdate();
    window->updateFullscreenInputState();
    window->presentation().setFullscreenAlpha(window->isBlockedByFullscreen() ? 0.F : 1.F);

    LAYOUTTARGET->assignToSpace(TARGETWORKSPACE->space());
    window->m_ruleApplicator->propertiesChanged(Desktop::Rule::RULE_PROP_PINNED);

    const auto PWORKSPACE = window->m_workspace;
    PWORKSPACE->rememberFocusedWindow(
        Desktop::viewState()->hitTest().windowAt(Input::mgr()->getMouseCoordsInternal(), Desktop::View::RESERVED_EXTENTS | Desktop::View::INPUT_EXTENTS));

    IPC::Socket2::sock()->postEvent({.event = "pin", .data = std::format("{:x},{}", rc<uintptr_t>(window.get()), sc<int>(wantPin))});
    Event::bus()->m_events.window.pin.emit(window);

    Render::renderer()->damageWindow(window, true);

    return {};
}

ActionResult Actions::fullscreenWindow(Fullscreen::eFullscreenMode mode, bool layoutAware, std::optional<PHLWINDOW> w) {
    auto window = xtract(w);
    if (!window)
        return {};

    if (Fullscreen::controller()->isFullscreen(window, mode))
        Fullscreen::controller()->setFullscreenMode(window, Fullscreen::FSMODE_NONE, std::nullopt, layoutAware);
    else
        Fullscreen::controller()->setFullscreenMode(window, mode, std::nullopt, layoutAware);

    return {};
}

ActionResult Actions::fullscreenWindow(Fullscreen::eFullscreenMode internalMode, Fullscreen::eFullscreenMode clientMode, bool layoutAware, std::optional<PHLWINDOW> w) {
    auto window = xtract(w);
    if (!window)
        return {};

    const bool KEEP_INTERNAL = (internalMode == -1);
    const bool KEEP_CLIENT   = (clientMode == -1);

    internalMode = std::clamp(internalMode, sc<Fullscreen::eFullscreenMode>(0), Fullscreen::FSMODE_FULLSCREEN);
    clientMode   = std::clamp(clientMode, sc<Fullscreen::eFullscreenMode>(0), Fullscreen::FSMODE_FULLSCREEN);

    window->m_ruleApplicator->syncFullscreenOverride(Desktop::Types::COverridableVar(false, Desktop::Types::PRIORITY_SET_PROP));

    const Fullscreen::SFullscreenMode NEW_MODES = {.internal = internalMode, .client = clientMode};

    if (const auto PAST_FS_MODES = Fullscreen::controller()->getFullscreenModes(window); PAST_FS_MODES.internal == NEW_MODES.internal && PAST_FS_MODES.client == NEW_MODES.client)
        Fullscreen::controller()->setFullscreenMode(window, Fullscreen::FSMODE_NONE, Fullscreen::FSMODE_NONE, layoutAware);
    else
        Fullscreen::controller()->setFullscreenMode(
            window, KEEP_INTERNAL ? std::optional<Fullscreen::eFullscreenMode>(std::nullopt) : std::optional<Fullscreen::eFullscreenMode>(NEW_MODES.internal),
            KEEP_CLIENT ? std::optional<Fullscreen::eFullscreenMode>(std::nullopt) : std::optional<Fullscreen::eFullscreenMode>(NEW_MODES.client), layoutAware);

    const auto WINDOW_FS_MODES = Fullscreen::controller()->getFullscreenModes(window);

    window->m_ruleApplicator->syncFullscreenOverride(Desktop::Types::COverridableVar(WINDOW_FS_MODES.internal == WINDOW_FS_MODES.client, Desktop::Types::PRIORITY_SET_PROP));

    return {};
}

ActionResult Actions::fullscreenWindow(eTogglableAction action, Fullscreen::eFullscreenMode mode, bool layoutAware, std::optional<PHLWINDOW> w) {
    if (action == TOGGLE_ACTION_TOGGLE)
        return fullscreenWindow(mode, layoutAware, w);

    auto window = xtract(w);
    if (!window)
        return actionError("hl.window.fullscreen: no target", eActionErrorLevel::WARNING, eActionErrorCode::NO_TARGET);

    // already in the requested state
    if (Fullscreen::controller()->isFullscreen(window, mode) == (action == TOGGLE_ACTION_ENABLE))
        return {};

    return fullscreenWindow(mode, layoutAware, window);
}

ActionResult Actions::fullscreenWindow(eTogglableAction action, Fullscreen::eFullscreenMode internalMode, Fullscreen::eFullscreenMode clientMode, bool layoutAware,
                                       std::optional<PHLWINDOW> w) {
    auto window = xtract(w);
    if (!window)
        return {};

    const auto CURRENT    = Fullscreen::controller()->getFullscreenModes(window);
    const bool AT_DESIRED = CURRENT.internal == internalMode && CURRENT.client == clientMode;

    // the non-togglable variant resets to none when the window is already in the requested state
    switch (action) {
        case TOGGLE_ACTION_TOGGLE:
            return fullscreenWindow(CURRENT.internal == internalMode ? Fullscreen::FSMODE_NONE : internalMode, CURRENT.client == clientMode ? Fullscreen::FSMODE_NONE : clientMode,
                                    layoutAware, window);
        case TOGGLE_ACTION_ENABLE: return AT_DESIRED ? ActionResult{} : fullscreenWindow(internalMode, clientMode, layoutAware, window);
        case TOGGLE_ACTION_DISABLE: return AT_DESIRED ? fullscreenWindow(internalMode, clientMode, layoutAware, window) : ActionResult{};
    }

    return {};
}

ActionResult Actions::moveToWorkspace(PHLWORKSPACE ws, bool silent, std::optional<PHLWINDOW> w) {
    auto window = xtract(w);
    if (!window)
        return {};

    if (!ws)
        return actionError("No workspace to move to", eActionErrorLevel::WARNING, eActionErrorCode::INVALID_ARGUMENT);

    if (ws == window->m_workspace)
        return {};

    auto       constraintGuard = Input::mgr()->pointerConstraints().suspend();

    const auto POLDWS = window->m_workspace;

    updateRelativeCursorCoords();
    Render::renderer()->damageWindow(window);

    if (silent) {
        const auto OLDMIDDLE = window->middle();
        Desktop::globalWindowController()->moveWindowToWorkspace(window, ws);

        if (window->m_workspace != POLDWS && window == Desktop::focusState()->window()) {
            if (const auto PATCOORDS =
                    Desktop::viewState()->hitTest().windowAt(OLDMIDDLE, Desktop::View::RESERVED_EXTENTS | Desktop::View::INPUT_EXTENTS | Desktop::View::ALLOW_FLOATING, window);
                PATCOORDS)
                Desktop::focusState()->fullWindowFocus(PATCOORDS, Desktop::FOCUS_REASON_KEYBIND);
            else {
                // try to focus anything. If there isn't anything, this will unfocus (nullptr)
                const auto PATWS = POLDWS->getFirstWindow();
                Desktop::focusState()->fullWindowFocus(PATWS, Desktop::FOCUS_REASON_KEYBIND);
            }
        }
    } else {
        PHLMONITOR pMonitor = nullptr;

        const auto FULLSCREENMODE = Fullscreen::controller()->getFullscreenModes(window).internal;
        Desktop::globalWindowController()->moveWindowToWorkspace(window, ws);
        pMonitor = ws->m_monitor.lock();
        Desktop::focusState()->rawMonitorFocus(pMonitor);
        Fullscreen::controller()->setFullscreenMode(window, FULLSCREENMODE);

        POLDWS->rememberFocusedWindow(POLDWS->getFirstWindow());

        if (ws->type() == Workspace::eWorkspaceType::SPECIAL)
            pMonitor->setSpecialWorkspace(ws);
        else if (POLDWS->type() == Workspace::eWorkspaceType::SPECIAL)
            POLDWS->m_monitor.lock()->setSpecialWorkspace(nullptr);

        pMonitor->changeWorkspace(ws);

        Desktop::focusState()->fullWindowFocus(window, Desktop::FOCUS_REASON_KEYBIND);
        window->warpCursor();
    }

    return {};
}

ActionResult Actions::moveToWorkspace(const std::string& ws, bool silent, std::optional<PHLWINDOW> w) {
    // nothing to move, don't create a workspace just to throw it away
    const auto WINDOW = xtract(w);
    if (!WINDOW)
        return {};

    const auto WORKSPACE = findOrCreateWorkspace(ws, false);
    const auto res       = Actions::moveToWorkspace(WORKSPACE, silent, WINDOW);
    if (WORKSPACE)
        WORKSPACE->ready();
    return res;
}

ActionResult Actions::moveFocus(Math::eDirection dir) {
    static auto PFULLCYCLE      = CConfigValue<Config::BOOL>("binds:movefocus_cycles_fullscreen");
    static auto PNEWTAKESOVERFS = CConfigValue<Config::INTEGER>("misc:on_focus_under_fullscreen");

    static auto PGROUPCYCLE      = CConfigValue<Config::BOOL>("binds:movefocus_cycles_groupfirst");
    static auto PMONITORFALLBACK = CConfigValue<Config::BOOL>("binds:window_direction_monitor_fallback");

    const auto  PLASTWINDOW = Desktop::focusState()->window();
    if (!PLASTWINDOW || !PLASTWINDOW->mapped() || !PLASTWINDOW->acceptsInput()) {
        if (*PMONITORFALLBACK)
            tryMoveFocusToMonitor(State::monitorState()->query().relativeTo(Desktop::focusState()->monitor()).inDirection(dir).run());
        return {};
    }

    const auto PWINDOWTOCHANGETO = *PFULLCYCLE && Fullscreen::controller()->isFullscreen(PLASTWINDOW) && !Fullscreen::controller()->layoutManagedFS(PLASTWINDOW) ?
        Desktop::windowState()->query().cycle(PLASTWINDOW,
                                              {.focusableOnly = true, .previous = dir != Math::DIRECTION_DOWN && dir != Math::DIRECTION_RIGHT, .allowFullscreenBlocked = true}) :
        Desktop::windowState()->query().inDirection(PLASTWINDOW, dir);

    if (*PGROUPCYCLE && PLASTWINDOW->grouping().group()) {
        auto isTheOnlyGroupOnWs = !PWINDOWTOCHANGETO && State::monitorState()->monitors().size() == 1;
        if (dir == Math::DIRECTION_LEFT && (PLASTWINDOW != PLASTWINDOW->grouping().group()->head() || isTheOnlyGroupOnWs)) {
            PLASTWINDOW->grouping().group()->moveCurrent(false);
            return {};
        } else if (dir == Math::DIRECTION_RIGHT && (PLASTWINDOW != PLASTWINDOW->grouping().group()->tail() || isTheOnlyGroupOnWs)) {
            PLASTWINDOW->grouping().group()->moveCurrent(true);
            return {};
        }
    }

    // cycling can hand back the current window when there's nothing else, let the monitor fallback run then
    if (PWINDOWTOCHANGETO && PWINDOWTOCHANGETO != PLASTWINDOW) {
        switchToWindow(PWINDOWTOCHANGETO,
                       (*PFULLCYCLE && *PNEWTAKESOVERFS == 1) && Fullscreen::controller()->isFullscreen(PLASTWINDOW) && !Fullscreen::controller()->layoutManagedFS(PLASTWINDOW));
        return {};
    }

    if (*PMONITORFALLBACK && tryMoveFocusToMonitor(State::monitorState()->query().relativeTo(Desktop::focusState()->monitor()).inDirection(dir).run()))
        return {};

    static auto PNOFALLBACK = CConfigValue<Config::BOOL>("general:no_focus_fallback");
    if (*PNOFALLBACK)
        return actionError(std::format("Nothing to focus to in direction {}", Math::toString(dir)), eActionErrorLevel::INFO, eActionErrorCode::NOT_FOUND);

    const auto PMONITOR = PLASTWINDOW->m_monitor.lock();
    if (!PMONITOR)
        return actionError("Window has no monitor", eActionErrorLevel::WARNING, eActionErrorCode::INVALID_STATE);

    const auto LASTWINDOWBOX = PLASTWINDOW->layoutBox();

    if (dir == Math::DIRECTION_LEFT || dir == Math::DIRECTION_RIGHT) {
        if (STICKS(LASTWINDOWBOX.x, PMONITOR->m_position.x) && STICKS(LASTWINDOWBOX.w, PMONITOR->m_size.x))
            return {};
    } else if (STICKS(LASTWINDOWBOX.y, PMONITOR->m_position.y) && STICKS(LASTWINDOWBOX.h, PMONITOR->m_size.y))
        return {};

    CBox box = PMONITOR->logicalBox();
    switch (dir) {
        case Math::DIRECTION_LEFT:
            box.x += box.w;
            box.w = 1;
            break;
        case Math::DIRECTION_RIGHT:
            box.x -= 1;
            box.w = 1;
            break;
        case Math::DIRECTION_UP:
            box.y += box.h;
            box.h = 1;
            break;
        case Math::DIRECTION_DOWN:
            box.y -= 1;
            box.h = 1;
            break;
        default: break;
    }

    const auto PWINDOWCANDIDATE = Desktop::windowState()->query().inDirection({.origin             = box,
                                                                               .workspace          = PMONITOR->getCurrentWorkspace(),
                                                                               .direction          = dir,
                                                                               .floatingPreference = PLASTWINDOW->isFloating(),
                                                                               .ignoreWindow       = PLASTWINDOW,
                                                                               .useVectorAngles    = PLASTWINDOW->isFloating()});
    if (PWINDOWCANDIDATE)
        switchToWindow(PWINDOWCANDIDATE);

    return {};
}

ActionResult Actions::focus(PHLWINDOW window) {
    if (!window)
        return {};

    const auto PWORKSPACE = window->m_workspace;
    if (!PWORKSPACE)
        return actionError("Window has no workspace", eActionErrorLevel::WARNING, eActionErrorCode::INVALID_STATE);

    auto constraintGuard = Input::mgr()->pointerConstraints().suspend();

    updateRelativeCursorCoords();

    if (Desktop::focusState()->monitor() && Desktop::focusState()->monitor()->m_activeWorkspace != window->m_workspace &&
        Desktop::focusState()->monitor()->m_activeSpecialWorkspace != window->m_workspace) {
        // the workspace change focuses its last window, don't let that pollute the focus history
        PWORKSPACE->rememberFocusedWindow(window);
        // NOLINTNEXTLINE
        Actions::changeWorkspace(PWORKSPACE);
    }

    Desktop::focusState()->fullWindowFocus(window, Desktop::FOCUS_REASON_DISPATCH_FOCUSWINDOW, nullptr, false);
    window->warpCursor();

    return {};
}

ActionResult Actions::moveInDirection(Math::eDirection dir, std::optional<PHLWINDOW> w) {
    auto window = xtract(w);
    if (!window)
        return {};

    if (Fullscreen::controller()->isFullscreen(window))
        return actionError("Can't move fullscreen window", eActionErrorLevel::WARNING, eActionErrorCode::INVALID_STATE);

    updateRelativeCursorCoords();

    Layout::mgr()->moveInDirection(window->layoutTarget(), dirToString(dir));
    window->warpCursor();

    return {};
}

ActionResult Actions::swapInDirection(Math::eDirection dir, std::optional<PHLWINDOW> w) {
    auto window = xtract(w);
    if (!window)
        return {};

    if (Fullscreen::controller()->isFullscreen(window))
        return actionError("Can't swap fullscreen window", eActionErrorLevel::WARNING, eActionErrorCode::INVALID_STATE);

    const auto PWINDOWTOCHANGETO = Desktop::windowState()->query().inDirection(window, dir);

    if (!PWINDOWTOCHANGETO || PWINDOWTOCHANGETO == window)
        return actionError("No window to swap with in that direction", eActionErrorLevel::INFO, eActionErrorCode::NOT_FOUND);

    if (Fullscreen::controller()->isFullscreen(PWINDOWTOCHANGETO))
        return actionError("Can't swap with a fullscreen window", eActionErrorLevel::WARNING, eActionErrorCode::INVALID_STATE);

    updateRelativeCursorCoords();
    Layout::mgr()->switchTargets(window->layoutTarget(), PWINDOWTOCHANGETO->layoutTarget(), true);
    window->warpCursor();

    return {};
}

ActionResult Actions::swapWith(PHLWINDOW other, std::optional<PHLWINDOW> w) {
    auto window = xtract(w);
    if (!window)
        return {};

    if (!other)
        return actionError("No window to swap with", eActionErrorLevel::INFO, eActionErrorCode::NOT_FOUND);

    if (other == window)
        return actionError("Can't swap a window with itself", eActionErrorLevel::WARNING, eActionErrorCode::INVALID_STATE);

    if (Fullscreen::controller()->isFullscreen(window) || Fullscreen::controller()->isFullscreen(other))
        return actionError("Can't swap fullscreen window", eActionErrorLevel::WARNING, eActionErrorCode::INVALID_STATE);

    updateRelativeCursorCoords();
    Layout::mgr()->switchTargets(window->layoutTarget(), other->layoutTarget(), true);
    window->warpCursor();

    return {};
}

ActionResult Actions::focusCurrentOrLast() {
    const auto& HISTORY = Desktop::History::windowTracker()->fullHistory();

    if (HISTORY.size() <= 1)
        return actionError("History too short", eActionErrorLevel::INFO, eActionErrorCode::NOT_FOUND);

    const auto PWINDOWPREV = HISTORY[HISTORY.size() - 2].lock();

    if (!PWINDOWPREV)
        return actionError("Window not found", eActionErrorLevel::INFO, eActionErrorCode::NOT_FOUND);

    switchToWindow(PWINDOWPREV);

    return {};
}

ActionResult Actions::focusUrgentOrLast() {
    const auto& HISTORY       = Desktop::History::windowTracker()->fullHistory();
    const auto  PWINDOWURGENT = Desktop::viewState()->query().urgent().runWindow();
    const auto  PWINDOWPREV   = Desktop::focusState()->window() ? (HISTORY.size() < 2 ? nullptr : HISTORY[1].lock()) : (HISTORY.empty() ? nullptr : HISTORY[0].lock());

    if (!PWINDOWURGENT && !PWINDOWPREV)
        return actionError("Window not found", eActionErrorLevel::INFO, eActionErrorCode::NOT_FOUND);

    switchToWindow(PWINDOWURGENT ? PWINDOWURGENT : PWINDOWPREV);

    return {};
}

ActionResult Actions::center(std::optional<PHLWINDOW> w) {
    auto window = xtract(w);
    if (!window || !window->isFloating() || Fullscreen::controller()->isFullscreen(window))
        return actionError("No floating window found", eActionErrorLevel::INFO, eActionErrorCode::NOT_FOUND);

    const auto PMONITOR = window->m_monitor.lock();
    if (!PMONITOR)
        return actionError("Window has no monitor", eActionErrorLevel::WARNING, eActionErrorCode::INVALID_STATE);

    Layout::mgr()->setTargetGeom(
        CBox{PMONITOR->logicalBoxMinusReserved().middle() - window->size(Desktop::View::IGeometric::GEOMETRIC_GOAL) / 2.F, window->layoutTarget()->position().size()},
        window->layoutTarget());

    return {};
}

ActionResult Actions::moveCursorToCorner(int corner, std::optional<PHLWINDOW> w) {
    auto window = xtract(w);
    if (!window)
        return {};

    if (corner < 0 || corner > 3)
        return actionError("Corner must be 0 - 3", eActionErrorLevel::ERROR, eActionErrorCode::INVALID_ARGUMENT);

    const auto BOX = window->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT);

    switch (corner) {
        case 0: Pointer::pointerController()->warpTo({BOX.x, BOX.y + BOX.h}, true); break;
        case 1: Pointer::pointerController()->warpTo({BOX.x + BOX.w, BOX.y + BOX.h}, true); break;
        case 2: Pointer::pointerController()->warpTo({BOX.x + BOX.w, BOX.y}, true); break;
        case 3: Pointer::pointerController()->warpTo(BOX.pos(), true); break;
        default: break;
    }

    return {};
}

ActionResult Actions::resize(const Vector2D& size, bool relative, std::optional<PHLWINDOW> w) {
    auto window = xtract(w);
    if (!window)
        return {};

    if (Fullscreen::controller()->isFullscreen(window))
        return actionError("Window is fullscreen", eActionErrorLevel::WARNING, eActionErrorCode::INVALID_STATE);

    if (!relative && (size.x < 1 || size.y < 1))
        return actionError("Invalid size", eActionErrorLevel::ERROR, eActionErrorCode::INVALID_ARGUMENT);

    const auto delta = relative ? size : size - window->size(Desktop::View::IGeometric::GEOMETRIC_GOAL);

    Layout::mgr()->resizeTarget(delta, window->layoutTarget());

    if (window->size(Desktop::View::IGeometric::GEOMETRIC_GOAL).x > 1 && window->size(Desktop::View::IGeometric::GEOMETRIC_GOAL).y > 1)
        window->setHidden(false);

    return {};
}

ActionResult Actions::move(const Vector2D& pos, bool relative, std::optional<PHLWINDOW> w) {
    auto window = xtract(w);
    if (!window)
        return {};

    if (Fullscreen::controller()->isFullscreen(window))
        return actionError("Window is fullscreen", eActionErrorLevel::WARNING, eActionErrorCode::INVALID_STATE);

    const auto delta = relative ? pos : pos - window->position(Desktop::View::IGeometric::GEOMETRIC_GOAL);

    Layout::mgr()->moveTarget(delta, window->layoutTarget());

    return {};
}

ActionResult Actions::tag(const std::string& tagStr, std::optional<PHLWINDOW> w) {
    auto window = xtract(w);
    if (!window)
        return {};

    if (window->m_ruleApplicator->m_tagKeeper.applyTag(tagStr)) {
        window->m_ruleApplicator->propertiesChanged(Desktop::Rule::RULE_PROP_TAG);
        window->presentation().refreshValues();
    }

    return {};
}

ActionResult Actions::clearTags(std::optional<PHLWINDOW> w) {
    auto window = xtract(w);
    if (!window)
        return {};

    if (window->m_ruleApplicator->m_tagKeeper.clearTags()) {
        window->m_ruleApplicator->propertiesChanged(Desktop::Rule::RULE_PROP_TAG);
        window->presentation().refreshValues();
    }

    return {};
}

ActionResult Actions::swapNext(const bool next, std::optional<PHLWINDOW> w) {
    auto window = xtract(w);
    if (!window)
        return {};

    const auto PLASTCYCLED =
        validMapped(window->m_lastCycledWindow) && window->m_lastCycledWindow->m_workspace == window->m_workspace ? window->m_lastCycledWindow.lock() : nullptr;

    auto toSwap = Desktop::windowState()->query().cycle(PLASTCYCLED ? PLASTCYCLED : window, {.focusableOnly = true, .previous = !next});

    if (toSwap == window)
        toSwap = Desktop::windowState()->query().cycle(window, {.focusableOnly = true, .previous = !next});

    if (!toSwap)
        return actionError("No window to swap with", eActionErrorLevel::INFO, eActionErrorCode::NOT_FOUND);

    Layout::mgr()->switchTargets(window->layoutTarget(), toSwap->layoutTarget(), false);
    window->m_lastCycledWindow = toSwap;
    Desktop::focusState()->fullWindowFocus(window, Desktop::FOCUS_REASON_KEYBIND);

    return {};
}

ActionResult Actions::alterZOrder(const std::string& mode, std::optional<PHLWINDOW> w) {
    auto window = xtract(w);
    if (!window)
        return {};

    if (mode == "top")
        Desktop::windowState()->raise(window);
    else if (mode == "bottom")
        Desktop::windowState()->lower(window);
    else
        return std::unexpected(std::format("Bad z-order position: {}", mode));

    Input::mgr()->simulateMouseMovement();

    return {};
}

template <typename T>
static void parsePropTrivial(Desktop::Types::COverridableVar<T>& prop, const std::string& s) {
    static_assert(std::is_same_v<T, bool> || std::is_same_v<T, Config::INTEGER> || std::is_same_v<T, int> || std::is_same_v<T, Config::FLOAT> || std::is_same_v<T, std::string>,
                  "Invalid type passed to parsePropTrivial");

    if (s == "unset") {
        prop.unset(Desktop::Types::PRIORITY_SET_PROP);
        return;
    }

    try {
        if constexpr (std::is_same_v<T, bool>) {
            if (s == "toggle")
                prop.increment(true, Desktop::Types::PRIORITY_SET_PROP);
            else
                prop = Desktop::Types::COverridableVar<T>(truthy(s), Desktop::Types::PRIORITY_SET_PROP);
        } else if constexpr (std::is_same_v<T, Config::INTEGER> || std::is_same_v<T, int>) {
            if (s.starts_with("relative")) {
                const auto VAL = std::stoi(s.substr(s.find(' ') + 1));
                prop.increment(VAL, Desktop::Types::PRIORITY_SET_PROP);
            } else
                prop = Desktop::Types::COverridableVar<T>(std::stoull(s), Desktop::Types::PRIORITY_SET_PROP);
        } else if constexpr (std::is_same_v<T, Config::FLOAT>) {
            if (s.starts_with("relative")) {
                const auto VAL = std::stof(s.substr(s.find(' ') + 1));
                prop.increment(VAL, Desktop::Types::PRIORITY_SET_PROP);
            } else
                prop = Desktop::Types::COverridableVar<T>(std::stof(s), Desktop::Types::PRIORITY_SET_PROP);
        } else if constexpr (std::is_same_v<T, std::string>)
            prop = Desktop::Types::COverridableVar<T>(s, Desktop::Types::PRIORITY_SET_PROP);
    } catch (...) { LOG(Log::ERR, "Hyprctl: parsePropTrivial: failed to parse setprop for {}", s); }
}

ActionResult Actions::setProp(const std::string& PROP, const std::string& VAL, std::optional<PHLWINDOW> w) {
    auto PWINDOW = xtract(w);
    if (!PWINDOW)
        return {};

    const auto calculateExpression = [&]() -> std::optional<Vector2D> {
        const auto EXPR = Math::parseExpressionVec2(VAL);
        return EXPR ? PWINDOW->calculateExpression(*EXPR) : std::nullopt;
    };

    try {
        if (PROP == "max_size") {
            const auto SIZE = calculateExpression();
            if (!SIZE) {
                LOG(Log::ERR, "failed to parse {} as an expression", VAL);
                return actionError("failed to parse expression", eActionErrorLevel::ERROR, eActionErrorCode::INVALID_ARGUMENT);
            }
            PWINDOW->m_ruleApplicator->maxSizeOverride(Desktop::Types::COverridableVar(*SIZE, Desktop::Types::PRIORITY_SET_PROP));
            PWINDOW->clampWindowSize(std::nullopt, PWINDOW->m_ruleApplicator->maxSize().value());
            PWINDOW->setHidden(false);
        } else if (PROP == "min_size") {
            const auto SIZE = calculateExpression();
            if (!SIZE) {
                LOG(Log::ERR, "failed to parse {} as an expression", VAL);
                return actionError("failed to parse expression", eActionErrorLevel::ERROR, eActionErrorCode::INVALID_ARGUMENT);
            }
            PWINDOW->m_ruleApplicator->minSizeOverride(Desktop::Types::COverridableVar(*SIZE, Desktop::Types::PRIORITY_SET_PROP));
            PWINDOW->clampWindowSize(PWINDOW->m_ruleApplicator->minSize().value(), std::nullopt);
            PWINDOW->setHidden(false);
        } else if (PROP == "active_border_color" || PROP == "inactive_border_color") {
            Config::CGradientValueData   colorData = {};

            Hyprutils::String::CVarList2 vars(VAL, 0, 's', true);

            if (vars.size() > 1) {
                for (int i = 1; i < sc<int>(vars.size()); ++i) {
                    const auto TOKEN = vars[i];
                    if (TOKEN.ends_with("deg"))
                        colorData.m_angle = std::stoi(std::string(TOKEN.substr(0, TOKEN.size() - 3))) * (std::numbers::pi / 180.0);
                    else
                        ParserUtils::parseColor(std::string(TOKEN)).transform([&colorData](const auto& e) { colorData.m_colors.push_back(e); });
                }
            } else if (VAL != "-1")
                ParserUtils::parseColor(VAL).transform([&colorData](const auto& e) { colorData.m_colors.push_back(e); });

            colorData.updateColorsOk();

            if (PROP == "active_border_color")
                PWINDOW->m_ruleApplicator->activeBorderColorOverride(Desktop::Types::COverridableVar(colorData, Desktop::Types::PRIORITY_SET_PROP));
            else
                PWINDOW->m_ruleApplicator->inactiveBorderColorOverride(Desktop::Types::COverridableVar(colorData, Desktop::Types::PRIORITY_SET_PROP));
        } else if (PROP == "opacity") {
            PWINDOW->m_ruleApplicator->alphaOverride(Desktop::Types::COverridableVar(
                Desktop::Types::SAlphaValue{std::stof(VAL), PWINDOW->m_ruleApplicator->alpha().valueOrDefault().overridden}, Desktop::Types::PRIORITY_SET_PROP));
        } else if (PROP == "opacity_inactive") {
            PWINDOW->m_ruleApplicator->alphaInactiveOverride(Desktop::Types::COverridableVar(
                Desktop::Types::SAlphaValue{std::stof(VAL), PWINDOW->m_ruleApplicator->alphaInactive().valueOrDefault().overridden}, Desktop::Types::PRIORITY_SET_PROP));
        } else if (PROP == "opacity_fullscreen") {
            PWINDOW->m_ruleApplicator->alphaFullscreenOverride(Desktop::Types::COverridableVar(
                Desktop::Types::SAlphaValue{std::stof(VAL), PWINDOW->m_ruleApplicator->alphaFullscreen().valueOrDefault().overridden}, Desktop::Types::PRIORITY_SET_PROP));
        } else if (PROP == "opacity_override") {
            PWINDOW->m_ruleApplicator->alphaOverride(Desktop::Types::COverridableVar(
                Desktop::Types::SAlphaValue{PWINDOW->m_ruleApplicator->alpha().valueOrDefault().alpha, sc<bool>(ParserUtils::parseInt(VAL).value_or(0))},
                Desktop::Types::PRIORITY_SET_PROP));
        } else if (PROP == "opacity_inactive_override") {
            PWINDOW->m_ruleApplicator->alphaInactiveOverride(Desktop::Types::COverridableVar(
                Desktop::Types::SAlphaValue{PWINDOW->m_ruleApplicator->alphaInactive().valueOrDefault().alpha, sc<bool>(ParserUtils::parseInt(VAL).value_or(0))},
                Desktop::Types::PRIORITY_SET_PROP));
        } else if (PROP == "opacity_fullscreen_override") {
            PWINDOW->m_ruleApplicator->alphaFullscreenOverride(Desktop::Types::COverridableVar(
                Desktop::Types::SAlphaValue{PWINDOW->m_ruleApplicator->alphaFullscreen().valueOrDefault().alpha, sc<bool>(ParserUtils::parseInt(VAL).value_or(0))},
                Desktop::Types::PRIORITY_SET_PROP));
        } else if (PROP == "allows_input")
            parsePropTrivial(PWINDOW->m_ruleApplicator->allowsInput(), VAL);
        else if (PROP == "decorate")
            parsePropTrivial(PWINDOW->m_ruleApplicator->decorate(), VAL);
        else if (PROP == "focus_on_activate")
            parsePropTrivial(PWINDOW->m_ruleApplicator->focusOnActivate(), VAL);
        else if (PROP == "keep_aspect_ratio")
            parsePropTrivial(PWINDOW->m_ruleApplicator->keepAspectRatio(), VAL);
        else if (PROP == "nearest_neighbor")
            parsePropTrivial(PWINDOW->m_ruleApplicator->nearestNeighbor(), VAL);
        else if (PROP == "no_anim")
            parsePropTrivial(PWINDOW->m_ruleApplicator->noAnim(), VAL);
        else if (PROP == "no_blur")
            parsePropTrivial(PWINDOW->m_ruleApplicator->noBlur(), VAL);
        else if (PROP == "no_dim")
            parsePropTrivial(PWINDOW->m_ruleApplicator->noDim(), VAL);
        else if (PROP == "no_focus")
            parsePropTrivial(PWINDOW->m_ruleApplicator->noFocus(), VAL);
        else if (PROP == "no_max_size")
            parsePropTrivial(PWINDOW->m_ruleApplicator->noMaxSize(), VAL);
        else if (PROP == "no_shadow")
            parsePropTrivial(PWINDOW->m_ruleApplicator->noShadow(), VAL);
        else if (PROP == "no_glow")
            parsePropTrivial(PWINDOW->m_ruleApplicator->noGlow(), VAL);
        else if (PROP == "no_wobble")
            parsePropTrivial(PWINDOW->m_ruleApplicator->noWobble(), VAL);
        else if (PROP == "no_shortcuts_inhibit")
            parsePropTrivial(PWINDOW->m_ruleApplicator->noShortcutsInhibit(), VAL);
        else if (PROP == "shortcuts_inhibit")
            parsePropTrivial(PWINDOW->m_ruleApplicator->shortcutsInhibit(), VAL);
        else if (PROP == "dim_around")
            parsePropTrivial(PWINDOW->m_ruleApplicator->dimAround(), VAL);
        else if (PROP == "opaque")
            parsePropTrivial(PWINDOW->m_ruleApplicator->opaque(), VAL);
        else if (PROP == "force_rgbx")
            parsePropTrivial(PWINDOW->m_ruleApplicator->RGBX(), VAL);
        else if (PROP == "sync_fullscreen")
            parsePropTrivial(PWINDOW->m_ruleApplicator->syncFullscreen(), VAL);
        else if (PROP == "immediate")
            parsePropTrivial(PWINDOW->m_ruleApplicator->tearing(), VAL);
        else if (PROP == "xray")
            parsePropTrivial(PWINDOW->m_ruleApplicator->xray(), VAL);
        else if (PROP == "render_unfocused")
            parsePropTrivial(PWINDOW->m_ruleApplicator->renderUnfocused(), VAL);
        else if (PROP == "no_follow_mouse")
            parsePropTrivial(PWINDOW->m_ruleApplicator->noFollowMouse(), VAL);
        else if (PROP == "no_screen_share")
            parsePropTrivial(PWINDOW->m_ruleApplicator->noScreenShare(), VAL);
        else if (PROP == "no_vrr")
            parsePropTrivial(PWINDOW->m_ruleApplicator->noVRR(), VAL);
        else if (PROP == "no_auto_hdr")
            parsePropTrivial(PWINDOW->m_ruleApplicator->noAutoHDR(), VAL);
        else if (PROP == "persistent_size")
            parsePropTrivial(PWINDOW->m_ruleApplicator->persistentSize(), VAL);
        else if (PROP == "stay_focused")
            parsePropTrivial(PWINDOW->m_ruleApplicator->stayFocused(), VAL);
        else if (PROP == "idle_inhibit")
            parsePropTrivial(PWINDOW->m_ruleApplicator->idleInhibitMode(), VAL);
        else if (PROP == "border_size")
            parsePropTrivial(PWINDOW->m_ruleApplicator->borderSize(), VAL);
        else if (PROP == "rounding") {
            auto& rounding = PWINDOW->m_ruleApplicator->rounding();
            if (VAL == "unset")
                rounding.unset(Desktop::Types::PRIORITY_SET_PROP);
            else {
                const auto value = Rounding::parseProp(VAL, PWINDOW->m_ruleApplicator->roundingValue());
                if (!value)
                    return actionError(value.error(), eActionErrorLevel::ERROR, eActionErrorCode::INVALID_ARGUMENT);
                rounding.set(*value, Desktop::Types::PRIORITY_SET_PROP);
            }
        } else if (PROP == "rounding_power")
            parsePropTrivial(PWINDOW->m_ruleApplicator->roundingPower(), VAL);
        else if (PROP == "scroll_mouse")
            parsePropTrivial(PWINDOW->m_ruleApplicator->scrollMouse(), VAL);
        else if (PROP == "scroll_touchpad")
            parsePropTrivial(PWINDOW->m_ruleApplicator->scrollTouchpad(), VAL);
        else if (PROP == "animation")
            parsePropTrivial(PWINDOW->m_ruleApplicator->animationStyle(), VAL);
        else
            return actionError("Invalid prop name", eActionErrorLevel::ERROR, eActionErrorCode::INVALID_ARGUMENT);

    } catch (std::exception& e) { return std::unexpected(std::format("Error parsing prop value: {}", std::string(e.what()))); }

    Desktop::globalWindowController()->updateAllWindowsDecorations();

    if (PROP == "no_vrr")
        Config::monitorRuleMgr()->ensureVRR();

    for (auto const& m : State::monitorState()->monitors()) {
        if (m->m_activeWorkspace)
            m->m_activeWorkspace->space()->recalculate();
    }

    return {};
}

ActionResult Actions::toggleGroup(std::optional<PHLWINDOW> w) {
    auto window = xtract(w);
    if (!window)
        return {};

    if (Fullscreen::controller()->isFullscreen(window))
        Fullscreen::controller()->setFullscreenMode(window, Fullscreen::FSMODE_NONE);

    if (!window->grouping().group())
        Desktop::View::CGroup::create({window});
    else
        window->grouping().group()->destroy();

    return {};
}

ActionResult Actions::changeGroupActive(bool forward, std::optional<PHLWINDOW> w) {
    auto window = xtract(w);
    if (!window)
        return {};

    if (!window->grouping().group())
        return actionError("Window is not in a group", eActionErrorLevel::WARNING, eActionErrorCode::INVALID_STATE);

    if (window->grouping().group()->size() == 1)
        return actionError("Only one window in group", eActionErrorLevel::INFO, eActionErrorCode::INVALID_STATE);

    window->grouping().group()->moveCurrent(forward);

    return {};
}

ActionResult Actions::setGroupActive(int index, std::optional<PHLWINDOW> w) {
    auto window = xtract(w);
    if (!window)
        return {};

    if (!window->grouping().group())
        return actionError("Window is not in a group", eActionErrorLevel::WARNING, eActionErrorCode::INVALID_STATE);

    if (window->grouping().group()->size() == 1)
        return actionError("Only one window in group", eActionErrorLevel::INFO, eActionErrorCode::INVALID_STATE);

    if (index <= 0)
        window->grouping().group()->setCurrent(window->grouping().group()->size() - 1);
    else if (sc<size_t>(index) > window->grouping().group()->size())
        return actionError("Index out of range", eActionErrorLevel::ERROR, eActionErrorCode::INVALID_ARGUMENT);
    else
        window->grouping().group()->setCurrent(index - 1);

    return {};
}

ActionResult Actions::changeWorkspace(PHLWORKSPACE ws, bool noFocus) {
    if (!ws)
        return actionError("Invalid workspace", eActionErrorLevel::WARNING, eActionErrorCode::NO_TARGET);

    static auto PHIDESPECIALONWORKSPACECHANGE = CConfigValue<Config::BOOL>("binds:hide_special_on_workspace_change");
    static auto PWORKSPACECENTERON            = CConfigValue<Config::INTEGER>("binds:workspace_center_on");

    const auto  PMONITOR = Desktop::focusState()->monitor();
    if (!PMONITOR)
        return actionError("No focused monitor", eActionErrorLevel::WARNING, eActionErrorCode::INVALID_STATE);

    auto constraintGuard = Input::mgr()->pointerConstraints().suspend();

    if (ws->type() == Workspace::eWorkspaceType::SPECIAL) {
        PMONITOR->setSpecialWorkspace(ws);
        Input::mgr()->simulateMouseMovement();
        return {};
    }

    const auto PMONITORWORKSPACEOWNER = PMONITOR == ws->m_monitor ? PMONITOR : ws->m_monitor.lock();
    if (!PMONITORWORKSPACEOWNER)
        return actionError("Workspace has no monitor", eActionErrorLevel::WARNING, eActionErrorCode::INVALID_STATE);

    updateRelativeCursorCoords();

    if (!noFocus)
        Desktop::focusState()->rawMonitorFocus(PMONITORWORKSPACEOWNER);

    if (*PHIDESPECIALONWORKSPACECHANGE)
        PMONITORWORKSPACEOWNER->setSpecialWorkspace(nullptr);
    PMONITORWORKSPACEOWNER->changeWorkspace(
        ws, noFocus ? sc<Monitor::eWorkspaceChangeProps>(Monitor::WORKSPACE_CHANGE_NO_MOUSE_MOVE | Monitor::WORKSPACE_CHANGE_NO_FOCUS) : Monitor::WORKSPACE_CHANGE_NO_MOUSE_MOVE);

    if (noFocus) {
        // Everything else is only relevant when we want to change the focus.
        // Thus, when `noFocus` is `true`, we can exit early here.
        return {};
    }

    if (PMONITOR != PMONITORWORKSPACEOWNER) {
        Vector2D middle  = PMONITORWORKSPACEOWNER->middle();
        auto     pWindow = ws->getFocusCandidate();

        if (pWindow) {
            Desktop::focusState()->fullWindowFocus(pWindow, Desktop::FOCUS_REASON_KEYBIND);
            if (*PWORKSPACECENTERON == 1)
                middle = pWindow->middle();
        } else
            Desktop::focusState()->rawWindowFocus(nullptr, Desktop::FOCUS_REASON_KEYBIND);

        Pointer::pointerController()->warpTo(middle);
    }

    if (!Input::mgr()->m_lastPointerHitOnLS) {
        if (Desktop::focusState()->surface())
            Input::mgr()->sendMotionEventsToFocused();
    }

    const static auto PWARPONWORKSPACECHANGE = CConfigValue<Config::INTEGER>("cursor:warp_on_change_workspace");
    const static auto PWARPONMONITORCHANGE   = CConfigValue<Config::INTEGER>("cursor:warp_on_monitor_change");

    const auto        WARP = ws->monitorID() == PMONITOR->id() || *PWARPONMONITORCHANGE == -1 ? *PWARPONWORKSPACECHANGE : *PWARPONMONITORCHANGE;

    if (WARP > 0) {
        auto PLAST     = ws->getLastFocusedWindow();
        auto HLSurface = Desktop::View::CWLSurface::fromResource(Seat::mgr()->m_state.pointerFocus.lock());

        if (PLAST && (!HLSurface || HLSurface->view()->type() == Desktop::View::VIEW_TYPE_WINDOW))
            PLAST->warpCursor(WARP == 2);
    }

    return {};
}

ActionResult Actions::changeWorkspace(const std::string& ws, bool noFocus) {
    const auto WORKSPACE = resolveWorkspaceForChange(ws);
    const auto res       = Actions::changeWorkspace(WORKSPACE, noFocus);
    if (WORKSPACE)
        WORKSPACE->ready();
    return res;
}

ActionResult Actions::renameWorkspace(PHLWORKSPACE ws, const std::string& s) {
    if (!ws)
        return actionError("Bad workspace", eActionErrorLevel::WARNING, eActionErrorCode::NO_TARGET);

    ws->rename(s);

    return {};
}

ActionResult Actions::changeWorkspaceID(PHLWORKSPACE ws, int64_t id) {
    if (!ws || !ws->numberedID())
        return actionError("Bad workspace", eActionErrorLevel::WARNING, eActionErrorCode::NO_TARGET);

    if (id <= 0 || id > UINT32_MAX || State::Workspace::state()->query().numbered(Workspace::SWorkspaceNumberedID{sc<uint32_t>(id)}).run())
        return actionError("ID is taken", eActionErrorLevel::WARNING, eActionErrorCode::INVALID_STATE);

    ws->changeID(Workspace::SWorkspaceNumberedID{sc<Workspace::WorkspaceIDContainer>(id)});

    return {};
}

ActionResult Actions::moveToMonitor(PHLWORKSPACE ws, PHLMONITOR mon) {
    if (!ws)
        return actionError("Bad workspace", eActionErrorLevel::WARNING, eActionErrorCode::NO_TARGET);
    if (!mon)
        return actionError("Bad monitor", eActionErrorLevel::WARNING, eActionErrorCode::NO_TARGET);

    State::Workspace::placementController()->moveWorkspaceToMonitor(ws, mon);

    return {};
}

ActionResult Actions::changeWorkspaceOnCurrentMonitor(PHLWORKSPACE ws) {
    if (!ws)
        return actionError("Bad workspace", eActionErrorLevel::WARNING, eActionErrorCode::NO_TARGET);

    const auto PCURRMONITOR = Desktop::focusState()->monitor();
    if (!PCURRMONITOR)
        return actionError("No focused monitor", eActionErrorLevel::WARNING, eActionErrorCode::INVALID_STATE);

    if (ws->m_monitor != PCURRMONITOR) {
        const auto POLDMONITOR = ws->m_monitor.lock();
        if (!POLDMONITOR)
            return actionError("Workspace has no monitor", eActionErrorLevel::WARNING, eActionErrorCode::INVALID_STATE);

        if (POLDMONITOR->m_activeWorkspace == ws) {
            State::Workspace::placementController()->swapActiveWorkspaces(POLDMONITOR, PCURRMONITOR);
            return {};
        } else {
            State::Workspace::placementController()->moveWorkspaceToMonitor(ws, PCURRMONITOR, true);
        }
    }

    return changeWorkspace(ws);
}

ActionResult Actions::changeWorkspaceOnCurrentMonitor(const std::string& ws) {
    const auto WORKSPACE = resolveWorkspaceForChange(ws);
    const auto res       = Actions::changeWorkspaceOnCurrentMonitor(WORKSPACE);
    if (WORKSPACE)
        WORKSPACE->ready();
    return res;
}

ActionResult Actions::toggleSpecial(PHLWORKSPACE special) {
    if (!special || special->type() != Workspace::eWorkspaceType::SPECIAL)
        return actionError("Bad special workspace", eActionErrorLevel::WARNING, eActionErrorCode::NO_TARGET);

    const auto PMONITOR = Desktop::focusState()->monitor();
    if (!PMONITOR)
        return actionError("No focused monitor", eActionErrorLevel::WARNING, eActionErrorCode::INVALID_STATE);

    bool requestedWorkspaceIsAlreadyOpen = false;
    auto specialOpenOnMonitor            = PMONITOR->m_activeSpecialWorkspace;

    for (auto const& m : State::monitorState()->monitors()) {
        if (m->m_activeSpecialWorkspace == special) {
            requestedWorkspaceIsAlreadyOpen = true;
            break;
        }
    }

    updateRelativeCursorCoords();

    PHLWORKSPACEREF focusedWorkspace;

    if (requestedWorkspaceIsAlreadyOpen && specialOpenOnMonitor == special) {
        PMONITOR->setSpecialWorkspace(nullptr);
        focusedWorkspace = PMONITOR->m_activeWorkspace;
    } else {
        PMONITOR->setSpecialWorkspace(special);
        focusedWorkspace = special;
    }

    const static auto PWARPONTOGGLESPECIAL = CConfigValue<Config::INTEGER>("cursor:warp_on_toggle_special");

    if (*PWARPONTOGGLESPECIAL > 0) {
        auto PLAST     = focusedWorkspace->getLastFocusedWindow();
        auto HLSurface = Desktop::View::CWLSurface::fromResource(Seat::mgr()->m_state.pointerFocus.lock());

        if (PLAST && (!HLSurface || HLSurface->view()->type() == Desktop::View::VIEW_TYPE_WINDOW))
            PLAST->warpCursor(*PWARPONTOGGLESPECIAL == 2);
    }

    return {};
}

ActionResult Actions::focusMonitor(PHLMONITOR mon) {
    if (!mon)
        return actionError("Bad monitor", eActionErrorLevel::WARNING, eActionErrorCode::NO_TARGET);

    tryMoveFocusToMonitor(mon);

    return {};
}

ActionResult Actions::swapActiveWorkspaces(PHLMONITOR mon1, PHLMONITOR mon2) {
    if (!mon1 || !mon2)
        return actionError("Bad monitor", eActionErrorLevel::WARNING, eActionErrorCode::NO_TARGET);

    if (mon1 == mon2)
        return {};

    State::Workspace::placementController()->swapActiveWorkspaces(mon1, mon2);

    return {};
}

ActionResult Actions::layoutMessage(const std::string& msg) {
    auto ret = Layout::mgr()->layoutMsg(msg);
    if (!ret)
        return std::unexpected(ret.error());
    return {};
}

ActionResult Actions::moveCursor(const Vector2D& pos) {
    Pointer::pointerController()->warpTo(pos, true);
    // may or may not refocus depending on the relevant config options
    Input::mgr()->refocus(std::nullopt, Input::eReFocusFlags::REFOCUS_POINTER_FORCE_SOFT | Input::eReFocusFlags::REFOCUS_KEYBOARD_FORCE_SOFT);
    return {};
}

ActionResult Actions::exit() {
    Event::bus()->m_events.exit.emit();

    if (Core::compositor()->m_finalRequests)
        return {};

    Core::compositor()->stopCompositor();
    return {};
}

ActionResult Actions::reloadConfig() {
    if (!Config::mgr()->configLoaded())
        return std::unexpected(std::string("Cannot trigger a reload while the config is already loading!"));
    // probably don't tear down state while stuff is actively running
    EventLoop::mgr()->doLater([] { Config::mgr()->reload(); });
    return {};
}

ActionResult Actions::forceRendererReload() {
    bool overAgain = false;

    for (auto const& m : State::monitorState()->monitors()) {
        if (!m->m_output)
            continue;

        auto rule = Config::monitorRuleMgr()->get(m);
        if (!m->applyMonitorRule(std::move(rule))) {
            overAgain = true;
            break;
        }
    }

    if (overAgain) // NOLINTNEXTLINE
        forceRendererReload();

    return {};
}

ActionResult Actions::toggleSwallow() {
    const auto WINDOW = Desktop::focusState()->window();
    if (WINDOW)
        WINDOW->swallowing().toggle();

    return {};
}

ActionResult Actions::dpms(eTogglableAction action, std::optional<PHLMONITOR> mon) {
    if (action > TOGGLE_ACTION_DISABLE)
        return actionError("Invalid DPMS action");

    for (auto const& m : State::monitorState()->allMonitors()) {
        if (!m->m_enabled)
            continue;

        if (mon.has_value() && m != mon.value())
            continue;

        bool enable = false;
        switch (action) {
            case TOGGLE_ACTION_TOGGLE: enable = !m->m_dpmsStatus; break;
            case TOGGLE_ACTION_ENABLE: enable = true; break;
            case TOGGLE_ACTION_DISABLE: enable = false; break;
        }

        m->setDPMS(enable);
        Core::compositor()->m_dpmsStateOn = enable;
    }

    Pointer::mgr()->recheckEnteredOutputs();

    return {};
}

ActionResult Actions::forceIdle(float seconds) {
    PROTO::idle->setTimers(seconds * 1000.0);
    return {};
}

ActionResult Actions::event(const std::string& data) {
    IPC::Socket2::sock()->postEvent({.event = "custom", .data = data});
    return {};
}

ActionResult Actions::lockGroup(eTogglableAction action, std::optional<PHLWINDOW> window) {
    const auto PWINDOW = xtract(window);
    if (!PWINDOW)
        return actionError("No window found", eActionErrorLevel::INFO, eActionErrorCode::NO_TARGET);

    if (!PWINDOW->grouping().group())
        return actionError("Window not in a group", eActionErrorLevel::WARNING, eActionErrorCode::INVALID_STATE);

    switch (action) {
        case TOGGLE_ACTION_TOGGLE: PWINDOW->grouping().group()->setLocked(!PWINDOW->grouping().group()->locked()); break;
        case TOGGLE_ACTION_ENABLE: PWINDOW->grouping().group()->setLocked(true); break;
        case TOGGLE_ACTION_DISABLE: PWINDOW->grouping().group()->setLocked(false); break;
    }

    PWINDOW->presentation().refreshValues();

    return {};
}

ActionResult Actions::lockAllGroups(eTogglableAction action) {
    switch (action) {
        case TOGGLE_ACTION_TOGGLE: Desktop::windowState()->setGroupsLocked(!Desktop::windowState()->groupsLocked()); break;
        case TOGGLE_ACTION_ENABLE: Desktop::windowState()->setGroupsLocked(true); break;
        case TOGGLE_ACTION_DISABLE: Desktop::windowState()->setGroupsLocked(false); break;
    }

    IPC::Socket2::sock()->postEvent({.event = "lockgroups", .data = Desktop::windowState()->groupsLocked() ? "1" : "0"});
    Desktop::globalWindowController()->updateAllWindowsDecorations();

    return {};
}

static void moveWindowIntoGroupHelper(PHLWINDOW pWindow, PHLWINDOW pWindowInDirection) {
    if (!pWindowInDirection->grouping().group() || pWindowInDirection->grouping().group()->denied())
        return;

    updateRelativeCursorCoords();

    if (pWindow->grouping().group())
        pWindow->grouping().group()->remove(pWindow);

    pWindowInDirection->grouping().group()->add(pWindow);
    pWindowInDirection->grouping().group()->setCurrent(pWindow);
    pWindow->presentation().updateDecorations();
    Desktop::focusState()->fullWindowFocus(pWindow, Desktop::FOCUS_REASON_DISPATCH_MOVEWINDOWINTOGROUP);
    pWindow->warpCursor();

    IPC::Socket2::sock()->postEvent({.event = "moveintogroup", .data = std::format("{:x}", rc<uintptr_t>(pWindow.get()))});
}

static void moveWindowOutOfGroupHelper(PHLWINDOW pWindow, Math::eDirection direction = Math::DIRECTION_DEFAULT) {
    static auto BFOCUSREMOVEDWINDOW = CConfigValue<Config::BOOL>("group:focus_removed_window");

    if (!pWindow->grouping().group())
        return;

    WP<Desktop::View::CGroup> group = pWindow->grouping().group();

    pWindow->grouping().group()->remove(pWindow, direction);

    if (*BFOCUSREMOVEDWINDOW || !group) {
        Desktop::focusState()->fullWindowFocus(pWindow, Desktop::FOCUS_REASON_KEYBIND);
        pWindow->warpCursor();
    } else {
        Desktop::focusState()->fullWindowFocus(group->current(), Desktop::FOCUS_REASON_KEYBIND);
        group->current()->warpCursor();
    }

    IPC::Socket2::sock()->postEvent({.event = "moveoutofgroup", .data = std::format("{:x}", rc<uintptr_t>(pWindow.get()))});
}

ActionResult Actions::moveIntoGroup(Math::eDirection direction, std::optional<PHLWINDOW> w) {
    static auto PIGNOREGROUPLOCK = CConfigValue<Config::BOOL>("binds:ignore_group_lock");

    if (!*PIGNOREGROUPLOCK && Desktop::windowState()->groupsLocked())
        return {};

    auto window = xtract(w);
    if (!window)
        return {};

    auto PWINDOWINDIR = Desktop::windowState()->query().inDirection(window, direction);

    if (!PWINDOWINDIR || !PWINDOWINDIR->grouping().group())
        return {};

    if (!*PIGNOREGROUPLOCK && (PWINDOWINDIR->grouping().group()->locked() || (window->grouping().group() && window->grouping().group()->locked())))
        return {};

    moveWindowIntoGroupHelper(window, PWINDOWINDIR);

    return {};
}

ActionResult Actions::moveOutOfGroup(Math::eDirection direction, std::optional<PHLWINDOW> w) {
    static auto PIGNOREGROUPLOCK = CConfigValue<Config::BOOL>("binds:ignore_group_lock");

    if (!*PIGNOREGROUPLOCK && Desktop::windowState()->groupsLocked())
        return actionError("Groups locked", eActionErrorLevel::INFO, eActionErrorCode::INVALID_STATE);

    auto window = xtract(w);
    if (!window)
        return {};

    if (!window->grouping().group())
        return actionError("Window not in a group", eActionErrorLevel::WARNING, eActionErrorCode::INVALID_STATE);

    moveWindowOutOfGroupHelper(window, direction);

    return {};
}

ActionResult Actions::moveGroupWindow(bool forward) {
    const auto PLASTWINDOW = Desktop::focusState()->window();
    if (!PLASTWINDOW)
        return actionError("No window found", eActionErrorLevel::INFO, eActionErrorCode::NO_TARGET);

    if (!PLASTWINDOW->grouping().group())
        return actionError("Window not in a group", eActionErrorLevel::WARNING, eActionErrorCode::INVALID_STATE);

    if (forward)
        PLASTWINDOW->grouping().group()->swapWithNext();
    else
        PLASTWINDOW->grouping().group()->swapWithLast();

    return {};
}

ActionResult Actions::moveWindowOrGroup(Math::eDirection direction, std::optional<PHLWINDOW> w) {
    static auto PIGNOREGROUPLOCK = CConfigValue<Config::BOOL>("binds:ignore_group_lock");

    auto        window = xtract(w);
    if (!window)
        return {};

    if (Fullscreen::controller()->isFullscreen(window))
        return {};

    if (!*PIGNOREGROUPLOCK && Desktop::windowState()->groupsLocked()) {
        Layout::mgr()->moveInDirection(window->layoutTarget(), dirToString(direction));
        return {};
    }

    const auto PWINDOWINDIR = Desktop::windowState()->query().inDirection(window, direction);

    const bool ISWINDOWGROUP       = !!window->grouping().group();
    const bool ISWINDOWGROUPLOCKED = ISWINDOWGROUP && window->grouping().group()->locked();
    const bool ISWINDOWGROUPSINGLE = ISWINDOWGROUP && window->grouping().group()->size() == 1;
    const bool ISWINDOWGROUPDENIED = ISWINDOWGROUP && window->grouping().group()->denied();

    updateRelativeCursorCoords();

    if (PWINDOWINDIR && PWINDOWINDIR->grouping().group()) {
        if (!*PIGNOREGROUPLOCK && (PWINDOWINDIR->grouping().group()->locked() || ISWINDOWGROUPLOCKED || ISWINDOWGROUPDENIED)) {
            Layout::mgr()->moveInDirection(window->layoutTarget(), dirToString(direction));
            window->warpCursor();
        } else
            moveWindowIntoGroupHelper(window, PWINDOWINDIR);
    } else if (PWINDOWINDIR) {
        if ((!*PIGNOREGROUPLOCK && ISWINDOWGROUPLOCKED) || !ISWINDOWGROUP || (ISWINDOWGROUPSINGLE && window->grouping().rules() & Desktop::View::GROUP_SET_ALWAYS)) {
            Layout::mgr()->moveInDirection(window->layoutTarget(), dirToString(direction));
            window->warpCursor();
        } else
            moveWindowOutOfGroupHelper(window, direction);
    } else if ((*PIGNOREGROUPLOCK || !ISWINDOWGROUPLOCKED) && ISWINDOWGROUP) {
        moveWindowOutOfGroupHelper(window, direction);
    } else if (!PWINDOWINDIR && !ISWINDOWGROUP) {
        Layout::mgr()->moveInDirection(window->layoutTarget(), dirToString(direction));
        window->warpCursor();
    }

    window->presentation().refreshValues();

    return {};
}

ActionResult Actions::denyWindowFromGroup(eTogglableAction action) {
    const auto PWINDOW = Desktop::focusState()->window();
    if (!PWINDOW || !PWINDOW->grouping().group())
        return {};

    switch (action) {
        case TOGGLE_ACTION_TOGGLE: PWINDOW->grouping().group()->setDenied(!PWINDOW->grouping().group()->denied()); break;
        case TOGGLE_ACTION_ENABLE: PWINDOW->grouping().group()->setDenied(true); break;
        case TOGGLE_ACTION_DISABLE: PWINDOW->grouping().group()->setDenied(false); break;
    }

    PWINDOW->presentation().refreshValues();

    return {};
}

ActionResult Actions::pass(std::optional<PHLWINDOW> w) {
    auto window = xtract(w);
    if (!window)
        return {};

    if (!Seat::mgr()->m_keyboard)
        return actionError("No keyboard connected", eActionErrorLevel::INFO, eActionErrorCode::NO_TARGET);

    auto        constraintGuard = Input::mgr()->pointerConstraints().suspend();

    const auto& S             = *Config::Actions::state();
    const auto  XWTOXW        = window->backend().isX11() && Desktop::focusState()->window() && Desktop::focusState()->window()->backend().isX11();
    const auto  LASTMOUSESURF = Seat::mgr()->m_state.pointerFocus.lock();
    const auto  LASTKBSURF    = Seat::mgr()->m_state.keyboardFocus.lock();

    if (!XWTOXW) {
        if (S.m_lastCode != 0)
            Seat::mgr()->setKeyboardFocus(window->wlSurface()->resource());
        else
            Seat::mgr()->setPointerFocus(window->wlSurface()->resource(), {1, 1});
    }

    Seat::mgr()->sendKeyboardMods(Input::mgr()->hyprlandModsToXkb(Seat::mgr()->m_keyboard.lock(), Input::mgr()->getModsFromAllKBs()), 0, 0, 0);

    if (S.m_passPressed == 1) {
        if (S.m_lastCode != 0)
            Seat::mgr()->sendKeyboardKey(S.m_timeLastMs, S.m_lastCode - 8, WL_KEYBOARD_KEY_STATE_PRESSED);
        else
            Seat::mgr()->sendPointerButton(S.m_timeLastMs, S.m_lastMouseCode, WL_POINTER_BUTTON_STATE_PRESSED);
    } else if (S.m_passPressed == 0) {
        if (S.m_lastCode != 0)
            Seat::mgr()->sendKeyboardKey(S.m_timeLastMs, S.m_lastCode - 8, WL_KEYBOARD_KEY_STATE_RELEASED);
        else
            Seat::mgr()->sendPointerButton(S.m_timeLastMs, S.m_lastMouseCode, WL_POINTER_BUTTON_STATE_RELEASED);
    } else {
        if (S.m_lastCode != 0) {
            Seat::mgr()->sendKeyboardKey(S.m_timeLastMs, S.m_lastCode - 8, WL_KEYBOARD_KEY_STATE_PRESSED);
            Seat::mgr()->sendKeyboardKey(S.m_timeLastMs, S.m_lastCode - 8, WL_KEYBOARD_KEY_STATE_RELEASED);
        } else {
            Seat::mgr()->sendPointerButton(S.m_timeLastMs, S.m_lastMouseCode, WL_POINTER_BUTTON_STATE_PRESSED);
            Seat::mgr()->sendPointerButton(S.m_timeLastMs, S.m_lastMouseCode, WL_POINTER_BUTTON_STATE_RELEASED);
        }
    }

    if (XWTOXW)
        return {};

    if (window->backend().isX11()) {
        if (S.m_lastCode != 0) {
            Seat::mgr()->m_state.keyboardFocus.reset();
            Seat::mgr()->m_state.keyboardFocusResource.reset();
        } else {
            Seat::mgr()->m_state.pointerFocus.reset();
            Seat::mgr()->m_state.pointerFocusResource.reset();
        }
    }

    const auto SL = window->position(Desktop::View::IGeometric::GEOMETRIC_GOAL) - Input::mgr()->getMouseCoordsInternal();

    if (S.m_lastCode != 0)
        Seat::mgr()->setKeyboardFocus(LASTKBSURF);
    else
        Seat::mgr()->setPointerFocus(LASTMOUSESURF, SL);

    return {};
}

ActionResult Actions::pass(Input::ModifierMask modMask, uint32_t key, std::optional<PHLWINDOW> w) {
    auto       window = xtract(w);

    const bool isMouse = key >= 272 && key < 0x160; // mouse button range

    if (!Seat::mgr()->m_keyboard && !isMouse)
        return actionError("No keyboard connected", eActionErrorLevel::INFO, eActionErrorCode::NO_TARGET);

    auto        constraintGuard = Input::mgr()->pointerConstraints().suspend();

    const auto& S           = *Config::Actions::state();
    const auto  LASTSURFACE = Desktop::focusState()->surface();

    if (window) {
        if (!isMouse)
            Seat::mgr()->setKeyboardFocus(window->wlSurface()->resource());
        else
            Seat::mgr()->setPointerFocus(window->wlSurface()->resource(), {1, 1});

        // if wl -> xwl, activate destination
        if (window->backend().isX11() && Desktop::focusState()->window() && !Desktop::focusState()->window()->backend().isX11())
            window->wlSurface()->activate(true);
        // if xwl -> xwl, send to current
        if (window->backend().isX11() && Desktop::focusState()->window() && Desktop::focusState()->window()->backend().isX11())
            window = nullptr;
    }

    Seat::mgr()->sendKeyboardMods(Seat::mgr()->m_keyboard ? Input::mgr()->hyprlandModsToXkb(Seat::mgr()->m_keyboard.lock(), modMask) : 0, 0, 0, 0);

    if (S.m_passPressed == 1) {
        if (!isMouse)
            Seat::mgr()->sendKeyboardKey(S.m_timeLastMs, key - 8, WL_KEYBOARD_KEY_STATE_PRESSED);
        else
            Seat::mgr()->sendPointerButton(S.m_timeLastMs, key, WL_POINTER_BUTTON_STATE_PRESSED);
    } else if (S.m_passPressed == 0) {
        if (!isMouse)
            Seat::mgr()->sendKeyboardKey(S.m_timeLastMs, key - 8, WL_KEYBOARD_KEY_STATE_RELEASED);
        else
            Seat::mgr()->sendPointerButton(S.m_timeLastMs, key, WL_POINTER_BUTTON_STATE_RELEASED);
    } else {
        if (!isMouse) {
            Seat::mgr()->sendKeyboardKey(S.m_timeLastMs, key - 8, WL_KEYBOARD_KEY_STATE_PRESSED);
            Seat::mgr()->sendKeyboardKey(S.m_timeLastMs, key - 8, WL_KEYBOARD_KEY_STATE_RELEASED);
        } else {
            Seat::mgr()->sendPointerButton(S.m_timeLastMs, key, WL_POINTER_BUTTON_STATE_PRESSED);
            Seat::mgr()->sendPointerButton(S.m_timeLastMs, key, WL_POINTER_BUTTON_STATE_RELEASED);
        }
    }

    Seat::mgr()->sendKeyboardMods(0, 0, 0, 0);

    if (!window)
        return {};

    if (window->backend().isX11()) {
        if (!isMouse) {
            Seat::mgr()->m_state.keyboardFocus.reset();
            Seat::mgr()->m_state.keyboardFocusResource.reset();
        } else {
            Seat::mgr()->m_state.pointerFocus.reset();
            Seat::mgr()->m_state.pointerFocusResource.reset();
        }
    }

    const auto SL = window->position(Desktop::View::IGeometric::GEOMETRIC_GOAL) - Input::mgr()->getMouseCoordsInternal();

    if (!isMouse)
        Seat::mgr()->setKeyboardFocus(LASTSURFACE);
    else
        Seat::mgr()->setPointerFocus(LASTSURFACE, SL);

    return {};
}

ActionResult Actions::sendKeyState(Input::ModifierMask modMask, uint32_t key, uint32_t keyState, std::optional<PHLWINDOW> w) {
    // keyState: 0 = up, 1 = down, 2 = repeat (down+down)
    const int oldPassPressed = Config::Actions::state()->m_passPressed;

    if (keyState == 1 || keyState == 2)
        Config::Actions::state()->m_passPressed = 1;
    else
        Config::Actions::state()->m_passPressed = 0;

    auto result = Actions::pass(modMask, key, w);

    if (keyState == 2 && result.has_value())
        result = Actions::pass(modMask, key, w);

    Config::Actions::state()->m_passPressed = oldPassPressed;

    return result;
}

ActionResult Actions::global(const std::string& action, const std::optional<bool> event) {
    const auto COLONPOS = action.find_first_of(':');
    if (COLONPOS == std::string::npos)
        return {};

    const auto APPID = action.substr(0, COLONPOS);
    const auto NAME  = action.substr(COLONPOS + 1);

    if (NAME.empty())
        return {};

    if (!PROTO::globalShortcuts->isTaken(APPID, NAME))
        return {};

    bool pressed = Config::Actions::state()->m_passPressed;
    if (event.has_value())
        pressed = event.value();

    PROTO::globalShortcuts->sendGlobalShortcutEvent(APPID, NAME, pressed);

    return {};
}

ActionResult Actions::mouse(const std::string& action) {
    const bool PRESSED = Config::Actions::state()->m_passPressed == 1;

    if (!PRESSED) {
        if (Layout::mgr()->dragController()->target())
            Layout::mgr()->endDragTarget();
        return {};
    }

    if (Layout::mgr()->dragController()->target())
        return {};

    eMouseBindMode mode = MBIND_RESIZE;

    if (action == "movewindow")
        mode = MBIND_MOVE;

    // resizewindow with optional ratio mode
    else {
        try {
            const auto SPACEPOS = action.find(' ');
            if (SPACEPOS != std::string::npos) {
                switch (std::stoi(action.substr(SPACEPOS + 1))) {
                    case 1: mode = MBIND_RESIZE_FORCE_RATIO; break;
                    case 2: mode = MBIND_RESIZE_BLOCK_RATIO; break;
                    default: break;
                }
            }
        } catch (...) { /* stoi failed, fall through to default resize */
        }
    }

    const auto      MOUSECOORDS = Input::mgr()->getMouseCoordsInternal();
    const PHLWINDOW PWINDOW = Desktop::viewState()->hitTest().windowAt(MOUSECOORDS, Desktop::View::RESERVED_EXTENTS | Desktop::View::INPUT_EXTENTS | Desktop::View::ALLOW_FLOATING);

    if (!PWINDOW)
        return SActionResult{.passEvent = true};

    if (!Fullscreen::controller()->isFullscreen(PWINDOW) && mode == MBIND_MOVE && PWINDOW->presentation().checkInputOnDecorations(INPUT_TYPE_DRAG_START, MOUSECOORDS))
        return {};

    Layout::mgr()->beginDragTarget(PWINDOW->layoutTarget(), mode);
    return {};
}

ActionResult Actions::setSubmap(const std::string& submap) {
    if (submap == "reset" || submap.empty()) {
        Config::Actions::state()->m_currentSubmap = "";
        IPC::Socket2::sock()->postEvent({.event = "submap", .data = ""});
        Event::bus()->m_events.keybinds.submap.emit(std::string(""));
        return {};
    }

    if (Keybinds::mgr()->registry().hasSubmap(submap)) {
        Config::Actions::state()->m_currentSubmap = submap;
        IPC::Socket2::sock()->postEvent({.event = "submap", .data = submap});
        Event::bus()->m_events.keybinds.submap.emit(submap);
        return {};
    }

    return std::unexpected(std::format("Cannot set submap {}, submap doesn't exist (wasn't registered!)", submap));
}

ActionResult Actions::cycleNext(const bool next, std::optional<bool> onlyTiled, std::optional<bool> onlyFloating, std::optional<PHLWINDOW> w) {
    auto window = xtract(w);

    if (!window) {
        const auto PMONITOR = Desktop::focusState()->monitor();
        if (!PMONITOR)
            return actionError("No focused monitor", eActionErrorLevel::WARNING, eActionErrorCode::INVALID_STATE);

        const auto PWS = PMONITOR->m_activeWorkspace;
        if (PWS && PWS->getWindowCount() > 0) {
            const auto PFIRST = PWS->getFirstWindow();
            switchToWindow(PFIRST);
        }
        return {};
    }

    // If requesting tiled-only and we're on a tiled window, try layout message for supported layouts
    if (onlyTiled.value_or(false) && !window->isFloating()) {
        if (const auto SPACE = window->layoutTarget()->space(); SPACE) {
            constexpr const std::array<const std::type_info*, 2> LAYOUTS_WITH_CYCLE_NEXT = {
                &typeid(Layout::Tiled::CMonocleAlgorithm),
                &typeid(Layout::Tiled::CMasterAlgorithm),
            };

            if (std::ranges::contains(LAYOUTS_WITH_CYCLE_NEXT, &typeid(*SPACE->algorithm()->tiledAlgo().get()))) {
                // NOLINTNEXTLINE
                Actions::layoutMessage(!next ? "cycleprev" : "cyclenext");
                return {};
            }
        }
    }

    // true = floating
    // false = tiling
    // either-or = either-or
    std::optional<bool> tileOrFloatOnly = std::nullopt;

    if (onlyTiled.value_or(false) != onlyFloating.value_or(false))
        tileOrFloatOnly = onlyFloating.value_or(false);

    const auto& cycled = Desktop::windowState()->query().cycle(window,
                                                               {.focusableOnly          = true,
                                                                .floating               = tileOrFloatOnly,
                                                                .previous               = !next,
                                                                .allowFullscreenBlocked = window->m_workspace && Fullscreen::controller()->hasFullscreen(window->m_workspace)});

    switchToWindow(cycled);

    return {};
}

ActionResult Actions::moveIntoOrCreateGroup(Math::eDirection dir, std::optional<PHLWINDOW> w) {
    static auto PIGNOREGROUPLOCK = CConfigValue<Config::INTEGER>("binds:ignore_group_lock");

    if (!*PIGNOREGROUPLOCK && Desktop::windowState()->groupsLocked())
        return {};

    if (dir == Math::DIRECTION_DEFAULT) {
        LOG(Log::ERR, "Cannot move into or create group in direction {}, unsupported direction. Supported: l,r,u/t,d/b", dirToString(dir));
        return std::unexpected(std::format("Cannot move into or create group in direction {}, unsupported direction. Supported: l,r,u/t,d/b", dirToString(dir)));
    }

    const auto PWINDOW = xtract(w);

    if (!PWINDOW)
        return {};

    auto PWINDOWINDIR = Desktop::windowState()->query().inDirection(PWINDOW, dir);

    if (!PWINDOWINDIR)
        return {};

    if (!PWINDOWINDIR->grouping().group()) {
        if (Fullscreen::controller()->isFullscreen(PWINDOWINDIR))
            return {};

        Desktop::View::CGroup::create({PWINDOWINDIR});
    }

    const auto GROUP = PWINDOWINDIR->grouping().group();

    if (!*PIGNOREGROUPLOCK && (GROUP->locked() || (PWINDOW->grouping().group() && PWINDOW->grouping().group()->locked())))
        return {};

    moveWindowIntoGroupHelper(PWINDOW, PWINDOWINDIR);

    return {};
}

ActionResult Actions::releaseInputCapture() {
    PROTO::inputCapture->forceRelease();
    return {};
}
