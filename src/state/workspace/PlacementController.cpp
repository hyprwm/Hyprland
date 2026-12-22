#include "PlacementController.hpp"

#include "../MonitorState.hpp"
#include "Resolver.hpp"
#include "State.hpp"

#include "../../config/shared/workspace/WorkspaceRuleManager.hpp"
#include "../../debug/log/Logger.hpp"
#include "../../workspace/HLWorkspace.hpp"
#include "../../desktop/state/FocusState.hpp"
#include "../../desktop/state/WindowState.hpp"
#include "../../desktop/state/ViewState.hpp"
#include "../../desktop/state/GlobalWindowController.hpp"
#include "../../desktop/view/window/Window.hpp"
#include "../../output/Monitor.hpp"
#include "../../layout/target/Target.hpp"
#include "../../layout/LayoutManager.hpp"
#include "../../layout/space/Space.hpp"
#include "../../fullscreen/FullscreenController.hpp"
#include "../../pointer/PointerManager.hpp"
#include "../../event/EventBus.hpp"
#include "../../animation/WorkspaceAnimationController.hpp"
#include "../../workspace/RegularWorkspace.hpp"
#include "../../workspace/query/Query.hpp"
#include "../../output/Damage.hpp"
#include "../../desktop/state/LayerState.hpp"
#include "../../desktop/view/window/WindowPresentation.hpp"
#include "../../config/ConfigValue.hpp"
#include "../../config/shared/monitor/MonitorRuleManager.hpp"
#include "../../input/InputManager.hpp"
#include "../../ipc/s2/S2.hpp"

#include <ranges>

using namespace State::Workspace;

static bool shouldWraparound(const Workspace::WorkspaceIDContainer id1, const Workspace::WorkspaceIDContainer id2) {
    static auto PWORKSPACEWRAPAROUND = CConfigValue<Config::BOOL>("animations:workspace_wraparound");

    if (!*PWORKSPACEWRAPAROUND)
        return false;

    int64_t lowestID  = INT64_MAX;
    int64_t highestID = INT64_MIN;

    for (auto const& w : State::Workspace::state()->workspaces()) {
        const auto ID = w->numberedID();
        if (!ID)
            continue;
        lowestID  = std::min(sc<int64_t>(*ID), lowestID);
        highestID = std::max(sc<int64_t>(*ID), highestID);
    }

    return std::min(id1, id2) == lowestID && std::max(id1, id2) == highestID;
}

static bool isFocusedWindowPinnedOn(const PHLMONITORREF& monitor) {
    const auto WINDOW = Desktop::focusState()->window();
    return WINDOW && (WINDOW->m_state & Desktop::View::WINDOW_STATE_PINNED) && WINDOW->m_monitor == monitor;
}

UP<CPlacementController>& State::Workspace::placementController() {
    static UP<CPlacementController> p;
    return p;
}

void CPlacementController::ensurePersistentWorkspacesPresent(PHLWORKSPACE pWorkspace, const FMoveWorkspace& moveWorkspace) const {
    ensurePersistentWorkspacesPresent(Config::workspaceRuleMgr()->getAllWorkspaceRules(), pWorkspace, moveWorkspace);
}

void CPlacementController::ensurePersistentWorkspacesPresent(const std::vector<SP<Config::CWorkspaceRule>>& rules, PHLWORKSPACE pWorkspace,
                                                             const FMoveWorkspace& moveWorkspace) const {
    if (!Desktop::focusState()->monitor())
        return;

    std::vector<PHLWORKSPACE> persistentFound;

    for (const auto& rulePtr : rules) {
        if (!rulePtr->isEnabled() || !rulePtr->m_isPersistent.value_or(false))
            continue;

        const auto&  rule = *rulePtr;

        PHLWORKSPACE PWORKSPACE = nullptr;
        // clang-format off-one-line
        Hyprutils::Utils::CScopeGuard x([&]() { if (PWORKSPACE) PWORKSPACE->ready(); });
        if (pWorkspace) {
            if (pWorkspace->matchesStaticSelector(rule.m_workspaceString))
                PWORKSPACE = pWorkspace;
            else
                continue;
        }

        auto PMONITOR = State::monitorState()->query().relativeTo(Desktop::focusState()->monitor()).configString(rule.m_monitor).run();

        if (!rule.m_monitor.empty() && !PMONITOR)
            continue; // don't do anything yet, as the monitor is not yet present.

        if (!PWORKSPACE) {
            const auto TARGET = resolver()->getWorkspaceTargetFromString(rule.m_workspaceString);
            if (!TARGET.valid()) {
                LOG(Log::ERR, "ensurePersistentWorkspacesPresent: couldn't resolve workspace {}", rule.m_workspaceString);
                continue;
            }
            if (TARGET.type == ::Workspace::eWorkspaceType::SPECIAL)
                continue;
            if (!PMONITOR)
                PMONITOR = Desktop::focusState()->monitor();

            PWORKSPACE = State::Workspace::state()->findOrCreate(TARGET, PMONITOR, false);
        }

        const auto REGULAR = dynamicPointerCast<::Workspace::CRegularWorkspace>(PWORKSPACE);
        if (!REGULAR)
            continue;

        if (!PMONITOR) {
            LOG(Log::ERR, "ensurePersistentWorkspacesPresent: couldn't resolve monitor for {}, skipping", rule.m_monitor);
            continue;
        }

        REGULAR->setPersistent(true);

        if (!pWorkspace)
            persistentFound.emplace_back(PWORKSPACE);

        if (PWORKSPACE) {
            if (PWORKSPACE->m_monitor == PMONITOR) {
                LOG(Log::DEBUG, "ensurePersistentWorkspacesPresent: workspace persistent {} already on {}", rule.m_workspaceString, PMONITOR->m_name);

                continue;
            }

            LOG(Log::DEBUG, "ensurePersistentWorkspacesPresent: workspace persistent {} not on {}, moving", rule.m_workspaceString, PMONITOR->m_name);
            moveWorkspace(PWORKSPACE, PMONITOR, false);
            continue;
        }
    }

    if (!pWorkspace) {
        // check non-persistent and downgrade if workspace is no longer persistent
        std::vector<PHLWORKSPACEREF> toDowngrade;
        for (auto& w : state()->workspaces()) {
            const auto REGULAR = dynamicPointerCast<::Workspace::CRegularWorkspace>(w.lock());
            if (!REGULAR || !REGULAR->isPersistent())
                continue;

            if (std::ranges::contains(persistentFound, w.lock()))
                continue;

            toDowngrade.emplace_back(w);
        }

        for (auto& ws : toDowngrade) {
            const auto REGULAR = dynamicPointerCast<::Workspace::CRegularWorkspace>(ws.lock());
            if (REGULAR)
                REGULAR->setPersistent(false);
        }
    }
}

void CPlacementController::ensureWorkspacesOnAssignedMonitors(const FMoveWorkspace& moveWorkspace) const {
    for (auto const& ws : state()->workspacesCopy()) {
        if (!ws || ws->type() == ::Workspace::eWorkspaceType::SPECIAL)
            continue;

        const auto RULE = Config::workspaceRuleMgr()->getWorkspaceRuleFor(ws);
        if (!RULE || RULE->m_monitor.empty())
            continue;

        const auto PMONITOR = State::monitorState()->query().relativeTo(Desktop::focusState()->monitor()).configString(RULE->m_monitor).run();
        if (!PMONITOR)
            continue;

        if (ws->m_monitor == PMONITOR)
            continue;

        LOG(Log::DEBUG, "ensureWorkspacesOnAssignedMonitors: moving workspace {} to {}", ws->displayName(), PMONITOR->m_name);
        moveWorkspace(ws, PMONITOR, true);
    }
}

void CPlacementController::swapActiveWorkspaces(PHLMONITOR pMonitorA, PHLMONITOR pMonitorB) const {
    const auto PWORKSPACEA = pMonitorA->m_activeWorkspace;
    const auto PWORKSPACEB = pMonitorB->m_activeWorkspace;

    PWORKSPACEA->m_monitor = pMonitorB;
    PWORKSPACEA->m_events.monitorChanged.emit();

    for (auto const& w : Desktop::windowState()->windows()) {
        if (w->m_workspace == PWORKSPACEA) {
            if (w->m_state & Desktop::View::WINDOW_STATE_PINNED) {
                w->m_workspace = PWORKSPACEB;
                continue;
            }

            w->m_monitor = pMonitorB;

            // additionally, move floating and fs windows manually
            if (w->isFloating())
                w->layoutTarget()->setPositionGlobal(w->layoutTarget()->position().translate(-pMonitorA->m_position + pMonitorB->m_position));

            if (Fullscreen::controller()->isFullscreen(w))
                w->setBox({pMonitorB->m_position, pMonitorB->m_size});

            w->updateToplevel();
        }
    }

    PWORKSPACEB->m_monitor = pMonitorA;
    PWORKSPACEB->m_events.monitorChanged.emit();

    for (auto const& w : Desktop::windowState()->windows()) {
        if (w->m_workspace == PWORKSPACEB) {
            if (w->m_state & Desktop::View::WINDOW_STATE_PINNED) {
                w->m_workspace = PWORKSPACEA;
                continue;
            }

            w->m_monitor = pMonitorA;

            // additionally, move floating and fs windows manually
            if (w->isFloating())
                w->layoutTarget()->setPositionGlobal(w->layoutTarget()->position().translate(-pMonitorB->m_position + pMonitorA->m_position));

            if (Fullscreen::controller()->isFullscreen(w))
                w->setBox({pMonitorA->m_position, pMonitorA->m_size});

            w->updateToplevel();
        }
    }

    pMonitorA->m_activeWorkspace = PWORKSPACEB;
    pMonitorB->m_activeWorkspace = PWORKSPACEA;

    Layout::mgr()->recalculateMonitor(pMonitorA);
    Layout::mgr()->recalculateMonitor(pMonitorB);

    Monitor::Damage::monitor(pMonitorB);
    Monitor::Damage::monitor(pMonitorA);

    Animation::Workspace::setFullscreenFadeAnimation(
        PWORKSPACEB, Fullscreen::controller()->hasFullscreen(PWORKSPACEB) ? Animation::Workspace::ANIMATION_TYPE_IN : Animation::Workspace::ANIMATION_TYPE_OUT);
    Animation::Workspace::setFullscreenFadeAnimation(
        PWORKSPACEA, Fullscreen::controller()->hasFullscreen(PWORKSPACEA) ? Animation::Workspace::ANIMATION_TYPE_IN : Animation::Workspace::ANIMATION_TYPE_OUT);

    if (pMonitorA->m_id == Desktop::focusState()->monitor()->m_id || pMonitorB->m_id == Desktop::focusState()->monitor()->m_id) {
        const auto LASTWIN = pMonitorA->m_id == Desktop::focusState()->monitor()->m_id ? PWORKSPACEB->getLastFocusedWindow() : PWORKSPACEA->getLastFocusedWindow();
        Desktop::focusState()->fullWindowFocus(LASTWIN ?
                                                   LASTWIN :
                                                   (Desktop::viewState()->hitTest().windowAt(
                                                       Pointer::mgr()->position(), Desktop::View::RESERVED_EXTENTS | Desktop::View::INPUT_EXTENTS | Desktop::View::ALLOW_FLOATING)),
                                               Desktop::FOCUS_REASON_DESKTOP_STATE_CHANGE);

        const auto PNEWWORKSPACE = pMonitorA->m_id == Desktop::focusState()->monitor()->m_id ? PWORKSPACEB : PWORKSPACEA;
        Event::bus()->m_events.workspace.active.emit(PNEWWORKSPACE);
    }

    // events
    Event::bus()->m_events.workspace.moveToMonitor.emit(PWORKSPACEA, pMonitorB);
    Event::bus()->m_events.workspace.moveToMonitor.emit(PWORKSPACEB, pMonitorA);
}

void CPlacementController::moveWorkspaceToMonitor(PHLWORKSPACE pWorkspace, PHLMONITOR pMonitor, bool noWarpCursor, bool carryFocus, bool replace) const {
    static auto PHIDESPECIALONWORKSPACECHANGE = CConfigValue<Config::BOOL>("binds:hide_special_on_workspace_change");

    if (!pWorkspace || !pMonitor)
        return;

    if (pWorkspace->m_monitor == pMonitor)
        return;

    LOG(Log::DEBUG, "moveWorkspaceToMonitor: Moving {} to monitor {}", pWorkspace->addressableName(), pMonitor->m_id);

    const auto POLDMON = pWorkspace->m_monitor.lock();

    if (pWorkspace->type() == ::Workspace::eWorkspaceType::SPECIAL && POLDMON && POLDMON->m_activeSpecialWorkspace == pWorkspace) {
        pMonitor->setSpecialWorkspace(pWorkspace);
        return;
    }

    const bool SWITCHINGISACTIVE = POLDMON ? POLDMON->m_activeWorkspace == pWorkspace : false;

    // fix old mon
    PHLWORKSPACE nextWorkspaceOnMonitor;
    // clang-format off-one-line
    Hyprutils::Utils::CScopeGuard x([&]() { if (nextWorkspaceOnMonitor) nextWorkspaceOnMonitor->ready(); });
    if (replace) {
        if (!SWITCHINGISACTIVE)
            nextWorkspaceOnMonitor = pWorkspace;
        else {
            PHLWORKSPACE newWorkspace; // for holding a ref to the new workspace that might be created

            for (auto const& w : state()->workspaces()) {
                if (w->m_monitor == POLDMON && w.lock() != pWorkspace && w->type() != ::Workspace::eWorkspaceType::SPECIAL) {
                    nextWorkspaceOnMonitor = w.lock();
                    break;
                }
            }

            if (!nextWorkspaceOnMonitor) {
                ::Workspace::WorkspaceIDContainer nextWorkspaceOnMonitorID = 1;

                while (state()->query().numbered(::Workspace::SWorkspaceNumberedID{nextWorkspaceOnMonitorID}).run() || [&]() -> bool {
                    const auto B = Config::workspaceRuleMgr()->getBoundMonitorForWS(std::to_string(nextWorkspaceOnMonitorID));
                    return B && B != POLDMON;
                }())
                    nextWorkspaceOnMonitorID++;

                LOG(Log::DEBUG, "moveWorkspaceToMonitor: Plugging gap with new {}", nextWorkspaceOnMonitorID);

                if (POLDMON)
                    newWorkspace = state()->createNumbered(::Workspace::SWorkspaceNumberedID{nextWorkspaceOnMonitorID}, POLDMON);
                nextWorkspaceOnMonitor = newWorkspace;
            }

            LOG(Log::DEBUG, "moveWorkspaceToMonitor: Plugging gap with existing {}", nextWorkspaceOnMonitor ? nextWorkspaceOnMonitor->addressableName() : "none");
            if (POLDMON)
                POLDMON->changeWorkspace(nextWorkspaceOnMonitor,
                                         (carryFocus || POLDMON != Desktop::focusState()->monitor()) ?
                                             sc<Monitor::eWorkspaceChangeProps>(Monitor::WORKSPACE_CHANGE_NO_MOUSE_MOVE | Monitor::WORKSPACE_CHANGE_NO_FOCUS) :
                                             Monitor::WORKSPACE_CHANGE_NO_MOUSE_MOVE);
        }
    }

    // move the workspace
    pWorkspace->m_monitor = pMonitor;
    pWorkspace->space()->recheckWorkArea();
    pWorkspace->m_events.monitorChanged.emit();

    for (auto const& w : Desktop::windowState()->windows()) {
        if (w->m_workspace == pWorkspace) {
            if (nextWorkspaceOnMonitor && (w->m_state & Desktop::View::WINDOW_STATE_PINNED)) {
                w->m_workspace = nextWorkspaceOnMonitor;
                continue;
            }

            w->m_monitor = pMonitor;

            // additionally, move floating and fs windows manually
            if (w->mapped() && !w->isHidden()) {
                if (POLDMON) {
                    if (w->isFloating())
                        w->layoutTarget()->setPositionGlobal(w->layoutTarget()->position().translate(-POLDMON->m_position + pMonitor->m_position));

                    if (Fullscreen::controller()->isFullscreen(w))
                        w->setBox({pMonitor->m_position, pMonitor->m_size});
                } else
                    w->layoutTarget()->setPositionGlobal(
                        CBox{Vector2D{
                                 (pMonitor->m_size.x != 0) ? sc<int>(w->position(Desktop::View::IGeometric::GEOMETRIC_GOAL).x) % sc<int>(pMonitor->m_size.x) : 0,
                                 (pMonitor->m_size.y != 0) ? sc<int>(w->position(Desktop::View::IGeometric::GEOMETRIC_GOAL).y) % sc<int>(pMonitor->m_size.y) : 0,
                             },
                             w->layoutTarget()->position().size()});
            }

            w->updateToplevel();
        }
    }

    if (carryFocus && SWITCHINGISACTIVE && POLDMON == Desktop::focusState()->monitor()) { // if it was active, preserve its' status. If it wasn't, don't.
        LOG(Log::DEBUG, "moveWorkspaceToMonitor: SWITCHINGISACTIVE, active {} -> {}", pMonitor->m_activeWorkspace ? pMonitor->m_activeWorkspace->addressableName() : "none",
            pWorkspace->addressableName());

        if (pMonitor->m_activeWorkspace) {
            pMonitor->m_activeWorkspace->setVisible(false);
            Animation::Workspace::startAnimation(pWorkspace, Animation::Workspace::ANIMATION_TYPE_OUT, false);
        }

        if (*PHIDESPECIALONWORKSPACECHANGE)
            pMonitor->setSpecialWorkspace(nullptr);

        Desktop::focusState()->rawMonitorFocus(pMonitor);

        auto oldWorkspace           = pMonitor->m_activeWorkspace;
        pMonitor->m_activeWorkspace = pWorkspace;

        if (oldWorkspace)
            oldWorkspace->m_events.activeChanged.emit();

        pWorkspace->m_events.activeChanged.emit();

        Layout::mgr()->recalculateMonitor(pMonitor);
        Monitor::Damage::monitor(pMonitor);

        Animation::Workspace::startAnimation(pWorkspace, Animation::Workspace::ANIMATION_TYPE_IN, true, true);
        pWorkspace->setVisible(true);

        if (!noWarpCursor)
            Pointer::mgr()->warpTo(pMonitor->m_position + pMonitor->m_transformedSize / 2.F);

        Input::mgr()->sendMotionEventsToFocused();
    }

    // finalize
    if (POLDMON) {
        Layout::mgr()->recalculateMonitor(POLDMON);
        if (POLDMON->m_activeWorkspace)
            Animation::Workspace::setFullscreenFadeAnimation(POLDMON->m_activeWorkspace,
                                                             Fullscreen::controller()->hasFullscreen(POLDMON->m_activeWorkspace) ? Animation::Workspace::ANIMATION_TYPE_IN :
                                                                                                                                   Animation::Workspace::ANIMATION_TYPE_OUT);
        Desktop::globalWindowController()->updateSuspendedStates();
    }

    Animation::Workspace::setFullscreenFadeAnimation(
        pWorkspace, Fullscreen::controller()->hasFullscreen(pWorkspace) ? Animation::Workspace::ANIMATION_TYPE_IN : Animation::Workspace::ANIMATION_TYPE_OUT);
    Desktop::globalWindowController()->updateSuspendedStates();

    // event
    Event::bus()->m_events.workspace.moveToMonitor.emit(pWorkspace, pMonitor);
}

void CPlacementController::changeWorkspace(PHLMONITOR monitor, const PHLWORKSPACE& pWorkspace, Monitor::eWorkspaceChangeProps flag) const {
    if (!pWorkspace)
        return;

    if (pWorkspace->type() == ::Workspace::eWorkspaceType::SPECIAL) {
        if (monitor->m_activeSpecialWorkspace != pWorkspace) {
            LOG(Log::DEBUG, "changeworkspace on special, togglespecialworkspace to {}", pWorkspace->addressableName());
            setSpecialWorkspace(monitor, pWorkspace, flag);
        }
        return;
    }

    if (pWorkspace == monitor->m_activeWorkspace)
        return;

    auto constraintGuard = Input::mgr()->pointerConstraints().suspend();

    if (!(flag & Monitor::WORKSPACE_CHANGE_INTERNAL)) {
        Input::mgr()->resetEmptyFocusCursor();
        Input::mgr()->releaseAllMouseButtons();
    }

    const auto POLDWORKSPACE   = monitor->m_activeWorkspace;
    monitor->m_activeWorkspace = pWorkspace;

    if (POLDWORKSPACE) {
        POLDWORKSPACE->setVisible(false);
        POLDWORKSPACE->m_events.activeChanged.emit();
    }

    pWorkspace->setVisible(true);

    if (!(flag & Monitor::WORKSPACE_CHANGE_INTERNAL)) {
        const auto NEW_ID     = pWorkspace->numberedID();
        const auto OLD_ID     = POLDWORKSPACE ? POLDWORKSPACE->numberedID() : std::nullopt;
        const auto ANIMTOLEFT = NEW_ID && OLD_ID && (shouldWraparound(*NEW_ID, *OLD_ID) ^ (*NEW_ID > *OLD_ID));
        const auto ANIMSTYLE  = pWorkspace->m_animationStyle;
        if (POLDWORKSPACE)
            Animation::Workspace::startAnimation(POLDWORKSPACE, Animation::Workspace::ANIMATION_TYPE_OUT, ANIMTOLEFT, false, ANIMSTYLE);
        Animation::Workspace::startAnimation(pWorkspace, Animation::Workspace::ANIMATION_TYPE_IN, ANIMTOLEFT, false, ANIMSTYLE);

        // move pinned windows
        for (auto const& w : Desktop::windowState()->windows()) {
            if (w->m_workspace == POLDWORKSPACE && (w->m_state & Desktop::View::WINDOW_STATE_PINNED))
                w->layoutTarget()->assignToSpace(pWorkspace->space());
        }

        if (!(flag & Monitor::WORKSPACE_CHANGE_NO_FOCUS) && !Desktop::focusState()->monitor()->m_activeSpecialWorkspace && !isFocusedWindowPinnedOn(monitor)) {
            static auto PFOLLOWMOUSE = CConfigValue<Config::INTEGER>("input:follow_mouse");

            auto        pWindow = pWorkspace->getLastFocusedWindow();

            if (!pWindow) {
                if (*PFOLLOWMOUSE == 1)
                    pWindow = Desktop::viewState()->hitTest().windowAt(Pointer::mgr()->position(),
                                                                       Desktop::View::RESERVED_EXTENTS | Desktop::View::INPUT_EXTENTS | Desktop::View::ALLOW_FLOATING);

                if (!pWindow)
                    pWindow = pWorkspace->getFocusCandidate();
            }

            Desktop::focusState()->fullWindowFocus(pWindow,
                                                   (flag & Monitor::WORKSPACE_CHANGE_WINDOW_FOCUS_CHANGE) ?
                                                       static_cast<Desktop::eFocusReason>(Desktop::FOCUS_REASON_WORKSPACE_CHANGE | Desktop::FOCUS_REASON_SWITCH_TO_WINDOW_HARD) :
                                                       Desktop::FOCUS_REASON_WORKSPACE_CHANGE);
        }

        if (!(flag & Monitor::WORKSPACE_CHANGE_NO_MOUSE_MOVE))
            Input::mgr()->simulateMouseMovement();

        Layout::mgr()->recalculateMonitor(monitor, Layout::CLayoutManager::RECALCULATE_MONITOR_REASON_WORKSPACE_CHANGE);

        if (!(flag & Monitor::WORKSPACE_CHANGE_NO_FOCUS)) {
            Event::bus()->m_events.workspace.active.emit(pWorkspace);
        }
    }

    // Reset layer surfaces state on workspace change
    Desktop::layerState()->clearAboveFullscreen(monitor);

    pWorkspace->m_events.activeChanged.emit();

    Monitor::Damage::monitor(monitor);

    Animation::Workspace::setFullscreenFadeAnimation(
        pWorkspace, Fullscreen::controller()->hasFullscreen(pWorkspace) ? Animation::Workspace::ANIMATION_TYPE_IN : Animation::Workspace::ANIMATION_TYPE_OUT);

    Config::monitorRuleMgr()->ensureVRR(monitor);

    Desktop::globalWindowController()->updateSuspendedStates();

    if (monitor->m_activeSpecialWorkspace)
        Animation::Workspace::setFullscreenFadeAnimation(monitor->m_activeSpecialWorkspace,
                                                         Fullscreen::controller()->hasFullscreen(monitor->m_activeSpecialWorkspace) ? Animation::Workspace::ANIMATION_TYPE_IN :
                                                                                                                                      Animation::Workspace::ANIMATION_TYPE_OUT);
}

void CPlacementController::setSpecialWorkspace(PHLMONITOR monitor, const PHLWORKSPACE& pWorkspace, Monitor::eWorkspaceChangeProps flag) const {
    if (monitor->m_activeSpecialWorkspace == pWorkspace)
        return;

    const auto POLDSPECIAL = monitor->m_activeSpecialWorkspace;

    monitor->setSpecialWorkspaceVisualState(!!pWorkspace);

    Monitor::Damage::monitor(monitor);

    auto constraintGuard = Input::mgr()->pointerConstraints().suspend();

    if (!pWorkspace) {
        // remove special if exists
        if (monitor->m_activeSpecialWorkspace) {
            monitor->m_activeSpecialWorkspace->setVisible(false);
            Animation::Workspace::startAnimation(monitor->m_activeSpecialWorkspace, Animation::Workspace::ANIMATION_TYPE_OUT, false, false,
                                                 monitor->m_activeSpecialWorkspace->m_animationStyle);
            IPC::Socket2::sock()->postEvent({"activespecial", std::format(",{}", monitor->m_name)});
            IPC::Socket2::sock()->postEvent({"activespecialv2", std::format(",,{}", monitor->m_name)});

            // Reset layer surface state when closing special workspace
            Desktop::layerState()->clearAboveFullscreen(monitor);
        }
        monitor->m_activeSpecialWorkspace.reset();

        if (POLDSPECIAL)
            POLDSPECIAL->m_events.activeChanged.emit();

        Layout::mgr()->recalculateMonitor(monitor, Layout::CLayoutManager::RECALCULATE_MONITOR_REASON_TOGGLE_SPECIAL_WORKSPACE);

        if (!((flag & Monitor::WORKSPACE_CHANGE_NO_FOCUS) && Desktop::focusState()->monitor() != monitor) && !isFocusedWindowPinnedOn(monitor)) {
            if (const auto PLAST = monitor->m_activeWorkspace->getLastFocusedWindow(); PLAST)
                Desktop::focusState()->fullWindowFocus(
                    PLAST,
                    (flag & Monitor::WORKSPACE_CHANGE_WINDOW_FOCUS_CHANGE) ?
                        static_cast<Desktop::eFocusReason>(Desktop::FOCUS_REASON_TOGGLE_SPECIAL_WORKSPACE | Desktop::FOCUS_REASON_SWITCH_TO_WINDOW_HARD) :
                        Desktop::FOCUS_REASON_TOGGLE_SPECIAL_WORKSPACE);
            else
                Input::mgr()->refocus();
        }

        Animation::Workspace::setFullscreenFadeAnimation(monitor->m_activeWorkspace,
                                                         Fullscreen::controller()->hasFullscreen(monitor->m_activeWorkspace) ? Animation::Workspace::ANIMATION_TYPE_IN :
                                                                                                                               Animation::Workspace::ANIMATION_TYPE_OUT);

        Config::monitorRuleMgr()->ensureVRR(monitor);

        Desktop::globalWindowController()->updateSuspendedStates();

        Event::bus()->m_events.workspace.specialActive.emit(nullptr, monitor);

        return;
    }

    if (monitor->m_activeSpecialWorkspace) {
        monitor->m_activeSpecialWorkspace->setVisible(false);
        Animation::Workspace::startAnimation(monitor->m_activeSpecialWorkspace, Animation::Workspace::ANIMATION_TYPE_OUT, false, false, pWorkspace->m_animationStyle);
    }

    bool wasActive = false;
    //close if open elsewhere
    const auto PMONITOR = pWorkspace->m_monitor.lock();

    if (PMONITOR && PMONITOR->m_activeSpecialWorkspace == pWorkspace) {
        PMONITOR->setSpecialWorkspaceVisualState(false);
        PMONITOR->m_activeSpecialWorkspace.reset();
        Layout::mgr()->recalculateMonitor(PMONITOR, Layout::CLayoutManager::RECALCULATE_MONITOR_REASON_TOGGLE_SPECIAL_WORKSPACE);
        Monitor::Damage::monitor(PMONITOR);
        if ((flag & Monitor::WORKSPACE_CHANGE_NO_FOCUS) && (Desktop::focusState()->monitor() == PMONITOR && !isFocusedWindowPinnedOn(PMONITOR))) {
            // leave focus behind
            if (const auto PLAST = PMONITOR->m_activeWorkspace->getLastFocusedWindow(); PLAST)
                Desktop::focusState()->fullWindowFocus(PLAST, Desktop::FOCUS_REASON_TOGGLE_SPECIAL_WORKSPACE);
            else
                Input::mgr()->refocus();
        }
        IPC::Socket2::sock()->postEvent({"activespecial", std::format(",{}", PMONITOR->m_name)});
        IPC::Socket2::sock()->postEvent({"activespecialv2", std::format(",,{}", PMONITOR->m_name)});

        // Reset layer surfaces state on the old monitor when special workspace is stolen
        Desktop::layerState()->clearAboveFullscreen(PMONITOR);

        const auto PACTIVEWORKSPACE = PMONITOR->m_activeWorkspace;
        Animation::Workspace::setFullscreenFadeAnimation(PACTIVEWORKSPACE,
                                                         PACTIVEWORKSPACE && Fullscreen::controller()->hasFullscreen(PACTIVEWORKSPACE) ? Animation::Workspace::ANIMATION_TYPE_IN :
                                                                                                                                         Animation::Workspace::ANIMATION_TYPE_OUT);

        wasActive = true;
    }

    // open special
    pWorkspace->m_monitor             = monitor;
    monitor->m_activeSpecialWorkspace = pWorkspace;
    monitor->m_activeSpecialWorkspace->setVisible(true);

    // Reset layer surface state when opening special workspace
    Desktop::layerState()->clearAboveFullscreen(monitor);

    if (POLDSPECIAL)
        POLDSPECIAL->m_events.activeChanged.emit();

    if (PMONITOR != monitor)
        pWorkspace->m_events.monitorChanged.emit();

    if (!wasActive)
        pWorkspace->m_events.activeChanged.emit();

    if (!wasActive)
        Animation::Workspace::startAnimation(pWorkspace, Animation::Workspace::ANIMATION_TYPE_IN, true, false, pWorkspace->m_animationStyle);

    for (auto const& w : Desktop::windowState()->windows()) {
        if (w->m_workspace == pWorkspace) {
            w->m_monitor = monitor;
            w->updateSurfaceScaleTransformDetails();
            w->presentation().setAnimationsToMove();

            const auto MIDDLE = w->middle();
            if (w->isFloating() &&
                VECNOTINRECT(MIDDLE, monitor->m_position.x, monitor->m_position.y, monitor->m_position.x + monitor->m_size.x, monitor->m_position.y + monitor->m_size.y) &&
                !w->backend().traits().overrideRedirect) {
                // if it's floating and the middle isn't on the current mon, move it to the center
                const auto PMONFROMMIDDLE = State::monitorState()->query().vec(MIDDLE).run();
                Vector2D   pos            = w->position(Desktop::View::IGeometric::GEOMETRIC_GOAL);
                if (VECNOTINRECT(MIDDLE, PMONFROMMIDDLE->m_position.x, PMONFROMMIDDLE->m_position.y, PMONFROMMIDDLE->m_position.x + PMONFROMMIDDLE->m_size.x,
                                 PMONFROMMIDDLE->m_position.y + PMONFROMMIDDLE->m_size.y)) {
                    // not on any monitor, center
                    pos = monitor->middle() - w->size(Desktop::View::IGeometric::GEOMETRIC_GOAL) / 2.f;
                } else
                    pos = pos - PMONFROMMIDDLE->m_position + monitor->m_position;

                w->layoutTarget()->setPositionGlobal(CBox{pos, w->layoutTarget()->position().size()});
            }
        }
    }

    Layout::mgr()->recalculateMonitor(monitor, Layout::CLayoutManager::RECALCULATE_MONITOR_REASON_TOGGLE_SPECIAL_WORKSPACE);

    if (!(flag & Monitor::WORKSPACE_CHANGE_NO_FOCUS) || (Desktop::focusState()->monitor() == monitor && !isFocusedWindowPinnedOn(monitor))) {
        // focus the workspace we just moved
        if (const auto PLAST = pWorkspace->getLastFocusedWindow(); PLAST)
            Desktop::focusState()->fullWindowFocus(
                PLAST,
                (flag & Monitor::WORKSPACE_CHANGE_WINDOW_FOCUS_CHANGE) ?
                    static_cast<Desktop::eFocusReason>(Desktop::FOCUS_REASON_TOGGLE_SPECIAL_WORKSPACE | Desktop::FOCUS_REASON_SWITCH_TO_WINDOW_HARD) :
                    Desktop::FOCUS_REASON_TOGGLE_SPECIAL_WORKSPACE);
        else
            Input::mgr()->refocus();
    }

    IPC::Socket2::sock()->postEvent({"activespecial", std::format("{},{}", pWorkspace->addressableName(), monitor->m_name)});
    IPC::Socket2::sock()->postEvent({"activespecialv2", std::format("{},{},{}", pWorkspace->addressableName(), pWorkspace->displayName(), monitor->m_name)});

    Monitor::Damage::monitor(monitor);

    Animation::Workspace::setFullscreenFadeAnimation(
        pWorkspace, Fullscreen::controller()->hasFullscreen(pWorkspace) ? Animation::Workspace::ANIMATION_TYPE_IN : Animation::Workspace::ANIMATION_TYPE_OUT);

    Config::monitorRuleMgr()->ensureVRR(monitor);

    Desktop::globalWindowController()->updateSuspendedStates();

    Event::bus()->m_events.workspace.specialActive.emit(pWorkspace, monitor);
}
