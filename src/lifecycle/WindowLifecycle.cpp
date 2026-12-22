#include "WindowLifecycle.hpp"

#include "../desktop/view/window/Window.hpp"
#include "../desktop/view/window/WindowMapContext.hpp"
#include "../desktop/view/window/WindowFullscreenPolicy.hpp"
#include "../desktop/view/window/WindowGroupMembership.hpp"
#include "../desktop/view/window/WindowSwallowController.hpp"
#include "../desktop/view/Group.hpp"
#include "../desktop/view/window/WindowEffectsController.hpp"
#include "../desktop/view/window/WindowPresentation.hpp"
#include "../fullscreen/FullscreenController.hpp"
#include "../input/InputManager.hpp"
#include "../seat/SeatManager.hpp"
#include "../layout/LayoutManager.hpp"
#include "../layout/target/WindowTarget.hpp"
#include "../desktop/state/FocusState.hpp"
#include "../actions/Actions.hpp"
#include "../config/ConfigValue.hpp"
#include "../output/Monitor.hpp"
#include "../state/MonitorState.hpp"
#include "../state/workspace/State.hpp"
#include "../state/workspace/Resolver.hpp"
#include "../token/TokenManager.hpp"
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
    if (!mapResolveMonitor(window, ctx))
        return;

    window->mapBegin(ctx);
    mapApplyWorkspaceToken(window, ctx);
    window->mapReleaseButtonsAfterLayerFocus();
    window->mapInitialize(ctx);
    mapApplyStaticRules(window, ctx);
    window->mapRestrictRules();
    mapMoveToRequestedWorkspace(window, ctx);
    mapMoveToRequestedMonitor(window, ctx);
    window->mapAnnounce(ctx);
    mapInsertIntoLayout(window, ctx);
    window->mapSetupGeometry();
    window->mapPrepareFocus(ctx);
    mapTakeOverFullscreen(window, ctx);
    window->mapApplyInitialFocus(ctx);
    mapApplyInitialFullscreen(window, ctx);
    window->mapRefreshProperties();
    window->mapRestoreFocusIfSilent(ctx);
    window->mapStartAnimations(ctx);
    mapSettleFullscreenAndPointer(window, ctx);
    window->mapFinish(ctx);
}

void CWindowLifecycle::unmap(PHLWINDOW window) {
    window->unmapWindow();
}

bool CWindowLifecycle::mapResolveMonitor(PHLWINDOW window, Desktop::View::SWindowMapContext& ctx) {
    ctx.monitor = Desktop::focusState()->monitor();
    if (!Desktop::focusState()->monitor()) {
        Desktop::focusState()->rawMonitorFocus(State::monitorState()->query().vec({}).run());
        ctx.monitor = Desktop::focusState()->monitor();
    }
    if (!ctx.monitor || (!ctx.monitor->m_activeSpecialWorkspace && !ctx.monitor->m_activeWorkspace)) {
        LOG(Log::ERR, "mapWindow: no valid monitor/workspace, aborting map for {:x}", (uintptr_t)window.get());
        return false;
    }
    ctx.workspace = ctx.monitor->m_activeSpecialWorkspace ? ctx.monitor->m_activeSpecialWorkspace : ctx.monitor->m_activeWorkspace;

    return true;
}

void CWindowLifecycle::mapApplyWorkspaceToken(PHLWINDOW window, Desktop::View::SWindowMapContext& ctx) {
    static auto PINITIALWSTRACKING = CConfigValue<Config::INTEGER>("misc:initial_workspace_tracking");

    // check for token
    if (*PINITIALWSTRACKING) {
        const auto WINDOWENV = window->getEnv();
        if (WINDOWENV.contains("HL_INITIAL_WORKSPACE_TOKEN")) {
            const auto SZTOKEN = WINDOWENV.at("HL_INITIAL_WORKSPACE_TOKEN");
            LOG(Log::DEBUG, "New window contains HL_INITIAL_WORKSPACE_TOKEN: {}", SZTOKEN);
            const auto TOKEN = Token::mgr()->getToken(SZTOKEN);
            if (TOKEN) {
                // find workspace and use it
                Desktop::View::SInitialWorkspaceToken WS = std::any_cast<Desktop::View::SInitialWorkspaceToken>(TOKEN->m_data);

                LOG(Log::DEBUG, "HL_INITIAL_WORKSPACE_TOKEN {} -> {}", SZTOKEN, WS.workspaceAddress);

                if (State::Workspace::state()->query().identity(WS.workspaceID, WS.workspaceAddress, WS.workspaceType).run() != window->m_workspace) {
                    ctx.requestedWorkspaceTarget =
                        State::Workspace::STarget{.id = WS.workspaceID, .address = WS.workspaceAddress, .displayName = WS.workspaceAddress, .type = WS.workspaceType};
                    ctx.workspaceSilent = true;
                }

                if (*PINITIALWSTRACKING == 1) // one-shot token
                    Token::mgr()->removeToken(TOKEN);
                else if (*PINITIALWSTRACKING == 2) { // persistent
                    if (WS.primaryOwner.expired()) {
                        WS.primaryOwner = window;
                        TOKEN->m_data   = WS;
                    }

                    window->m_initialWorkspaceToken = SZTOKEN;
                }
            }
        }
    }
}

void CWindowLifecycle::mapApplyStaticRules(PHLWINDOW window, Desktop::View::SWindowMapContext& ctx) {
    const bool recheck = window->m_ruleApplicator->readStaticRules();
    mapApplyPlacementRules(window, ctx);
    window->mapApplyWindowRules(ctx);
    if (recheck) {
        window->m_ruleApplicator->recheckStaticRules();
        mapApplyPlacementRules(window, ctx);
        window->mapApplyWindowRules(ctx);
    }
}

void CWindowLifecycle::mapApplyPlacementRules(PHLWINDOW window, Desktop::View::SWindowMapContext& ctx) {
    if (!window->m_ruleApplicator->static_.monitor.empty()) {
        const auto& MONITORSTR = window->m_ruleApplicator->static_.monitor;
        if (MONITORSTR == "unset")
            window->m_monitor = ctx.monitor;
        else {
            const auto ARGPOS = MONITORSTR.find_last_of(' ');
            ctx.monitorSilent = ARGPOS != std::string::npos && MONITORSTR.substr(ARGPOS).contains("silent");
            const auto MONITOR =
                State::monitorState()->query().relativeTo(Desktop::focusState()->monitor()).configString(ctx.monitorSilent ? MONITORSTR.substr(0, ARGPOS) : MONITORSTR).run();

            if (MONITOR) {
                window->m_monitor = MONITOR;

                const auto PMONITORFROMID = window->m_monitor.lock();

                if (window->m_monitor != ctx.monitor && !ctx.monitorSilent) // NOLINTNEXTLINE
                    Actions::focusMonitor(PMONITORFROMID);

                ctx.monitor = PMONITORFROMID;

                window->m_workspace = ctx.monitor->m_activeSpecialWorkspace ? ctx.monitor->m_activeSpecialWorkspace : ctx.monitor->m_activeWorkspace;
                ctx.workspace       = window->m_workspace;

                LOG(Log::DEBUG, "Rule monitor, applying to {:mw}", window);
                ctx.requestedFSMonitor = MONITOR_INVALID;
            } else
                LOG(Log::ERR, "No monitor in monitor {} rule", MONITORSTR);
        }
    }

    if (!window->m_ruleApplicator->static_.workspace.empty()) {
        const auto WORKSPACERQ = window->m_ruleApplicator->static_.workspace;
        ctx.requestedWorkspaceTarget.reset();

        if (WORKSPACERQ == "unset")
            ctx.requestedWorkspace = "";
        else
            ctx.requestedWorkspace = WORKSPACERQ;

        const auto JUSTWORKSPACE = WORKSPACERQ.contains(' ') ? WORKSPACERQ.substr(0, WORKSPACERQ.find_first_of(' ')) : WORKSPACERQ;

        const auto RULE_TARGET = State::Workspace::resolver()->getWorkspaceTargetFromString(JUSTWORKSPACE, ctx.monitor);
        if (RULE_TARGET.valid() && State::Workspace::state()->find(RULE_TARGET) == ctx.workspace)
            ctx.requestedWorkspace = "";

        LOG(Log::DEBUG, "Rule workspace matched by {}, {} applied.", window, window->m_ruleApplicator->static_.workspace);
        ctx.requestedFSMonitor = MONITOR_INVALID;
    }
}

void CWindowLifecycle::mapMoveToRequestedWorkspace(PHLWINDOW window, Desktop::View::SWindowMapContext& ctx) {
    Hyprutils::String::CVarList2 WORKSPACEARGS = Hyprutils::String::CVarList2(std::move(ctx.requestedWorkspace), 0, ' ', false, false);

    if (ctx.requestedWorkspaceTarget || !WORKSPACEARGS[0].empty()) {
        State::Workspace::STarget target;
        if (WORKSPACEARGS.contains("silent"))
            ctx.workspaceSilent = true;

        auto joined = WORKSPACEARGS.join(" ", 0, ctx.workspaceSilent ? WORKSPACEARGS.size() - 1 : 0);
        if (ctx.requestedWorkspaceTarget)
            target = *ctx.requestedWorkspaceTarget;
        else if (joined.starts_with("empty") && ctx.workspace->getWindowCount() == 0)
            target = {.id = ctx.workspace->id(), .address = ctx.workspace->addressableName(), .displayName = ctx.workspace->displayName(), .type = ctx.workspace->type()};
        else
            target = State::Workspace::resolver()->getWorkspaceTargetFromString(joined);

        if (target.valid()) {
            auto pWorkspace = State::Workspace::state()->findOrCreate(target, window->m_monitor.lock(), false);

            if (!pWorkspace) {
                LOG(Log::ERR, "Failed to create requested workspace {}", joined);
                ctx.workspaceSilent = false;
            } else {
                ctx.workspace = pWorkspace;

                window->m_workspace = pWorkspace;
                window->m_monitor   = pWorkspace->m_monitor;

                if (window->m_monitor && window->m_monitor->m_activeSpecialWorkspace && pWorkspace->type() != Workspace::eWorkspaceType::SPECIAL)
                    ctx.workspaceSilent = true;

                if (!ctx.workspaceSilent) {
                    if (pWorkspace->type() == Workspace::eWorkspaceType::SPECIAL && pWorkspace->m_monitor)
                        pWorkspace->m_monitor->setSpecialWorkspace(pWorkspace);
                    else if (ctx.monitor->m_activeWorkspace != pWorkspace && !(window->m_state & Desktop::View::WINDOW_STATE_NO_INITIAL_FOCUS)) // NOLINTNEXTLINE
                        Actions::changeWorkspace(pWorkspace);

                    ctx.monitor = Desktop::focusState()->monitor();
                }

                ctx.requestedFSMonitor = MONITOR_INVALID;
            }
        } else
            ctx.workspaceSilent = false;
    }
}

void CWindowLifecycle::mapMoveToRequestedMonitor(PHLWINDOW window, Desktop::View::SWindowMapContext& ctx) {
    if (window->m_fullscreenPolicy->requestSuppression().fullscreenOutput)
        ctx.requestedFSMonitor = MONITOR_INVALID;
    else if (ctx.requestedFSMonitor != MONITOR_INVALID) {
        if (const auto PM = State::monitorState()->query().id(ctx.requestedFSMonitor).run(); PM)
            window->m_monitor = PM;

        const auto PMONITORFROMID = window->m_monitor.lock();

        if (window->m_monitor != ctx.monitor) { // NOLINTNEXTLINE
            Actions::focusMonitor(PMONITORFROMID);
            ctx.monitor = PMONITORFROMID;
        }
        window->m_workspace = ctx.monitor->m_activeSpecialWorkspace ? ctx.monitor->m_activeSpecialWorkspace : ctx.monitor->m_activeWorkspace;
        ctx.workspace       = window->m_workspace;

        LOG(Log::DEBUG, "Requested monitor, applying to {:mw}", window);
    }
}

void CWindowLifecycle::mapInsertIntoLayout(PHLWINDOW window, Desktop::View::SWindowMapContext& ctx) {
    static auto PAUTOGROUP = CConfigValue<Config::BOOL>("group:auto_group");

    if (window->m_swallowing->activate()) {
        ;
    } else if (*PAUTOGROUP                                                                                  // auto_group enabled
               && Desktop::focusState()->window()                                                           // focused window exists
               && window->m_grouping->canBeGroupedInto(Desktop::focusState()->window()->grouping().group()) // we can group
               && Desktop::focusState()->window()->m_workspace == window->m_workspace                       // workspaces match, we're not opening on another ws
               && !window->suggestsFloat() && !ctx.traits.overrideRedirect                                  // not a window that should float or X11
               && !(window->m_target->floating() && !Desktop::focusState()->window()->isFloating())         // do not auto-group a floated window into a tiled group
               && !ctx.traits.modal                                                                         // no modal grouping
    ) {
        // add to group if we are focused on one
        Desktop::focusState()->window()->grouping().group()->add(window);
    } else
        Layout::mgr()->newTarget(window->m_target, window->m_workspace->space());

    if (!window->m_grouping->group() && (window->m_grouping->rules() & Desktop::View::GROUP_SET))
        Desktop::View::CGroup::create({window->m_self});
}

void CWindowLifecycle::mapTakeOverFullscreen(PHLWINDOW window, Desktop::View::SWindowMapContext& ctx) {
    static auto PNEWTAKESOVERFS = CConfigValue<Config::INTEGER>("misc:on_focus_under_fullscreen");

    if (Fullscreen::controller()->hasFullscreen(window->m_workspace) && !ctx.requestedInternalFSMode.has_value() && !ctx.requestedClientFSMode.has_value() &&
        !window->m_target->floating()) {
        if (*PNEWTAKESOVERFS == 0)
            window->m_state |= Desktop::View::WINDOW_STATE_NO_INITIAL_FOCUS;
        else if (*PNEWTAKESOVERFS == 1)
            ctx.requestedInternalFSMode = Fullscreen::controller()->getFullscreenModes(window->m_workspace).internal;
        else if (*PNEWTAKESOVERFS == 2)
            Fullscreen::controller()->setFullscreenMode(Fullscreen::controller()->getFullscreenWindow(window->m_workspace), Fullscreen::FSMODE_NONE, std::nullopt);
    }
}

void CWindowLifecycle::mapApplyInitialFullscreen(PHLWINDOW window, Desktop::View::SWindowMapContext& ctx) {
    if (ctx.requestedClientFSMode == Fullscreen::FSMODE_FULLSCREEN && window->m_fullscreenPolicy->requestSuppression().fullscreen)
        ctx.requestedClientFSMode.reset();
    if (ctx.requestedClientFSMode == Fullscreen::FSMODE_MAXIMIZED && window->m_fullscreenPolicy->requestSuppression().maximize)
        ctx.requestedClientFSMode.reset();

    if (!(window->m_state & Desktop::View::WINDOW_STATE_NO_INITIAL_FOCUS) &&
        (ctx.requestedInternalFSMode.has_value() || ctx.requestedClientFSMode.has_value() || ctx.requestedFSState.has_value())) {
        // fix fullscreen on requested (basically do a switcheroo)
        std::optional<bool> wasFullscreenLayoutHandled = std::nullopt;
        if (Fullscreen::controller()->hasFullscreen(window->m_workspace)) {
            auto fsWindow              = Fullscreen::controller()->getFullscreenWindow(window->m_workspace);
            wasFullscreenLayoutHandled = Fullscreen::controller()->layoutManagedFS(fsWindow);
            Fullscreen::controller()->setFullscreenMode(fsWindow, Fullscreen::FSMODE_NONE);
        }
        window->m_realPosition->warp();
        window->m_realSize->warp();
        window->m_effects->reset();
        if (ctx.requestedFSState.has_value()) {
            window->m_ruleApplicator->syncFullscreenOverride(Desktop::Types::COverridableVar(false, Desktop::Types::PRIORITY_WINDOW_RULE));
            Fullscreen::controller()->setFullscreenMode(window, ctx.requestedFSState.value().internal, ctx.requestedFSState.value().client, wasFullscreenLayoutHandled);
        } else if (ctx.requestedInternalFSMode.has_value() && ctx.requestedClientFSMode.has_value() && !window->m_ruleApplicator->syncFullscreen().valueOrDefault())
            Fullscreen::controller()->setFullscreenMode(window, ctx.requestedInternalFSMode, ctx.requestedClientFSMode, wasFullscreenLayoutHandled);
        else if (ctx.requestedInternalFSMode.has_value() || ctx.requestedClientFSMode.has_value())
            Fullscreen::controller()->setFullscreenMode(window, ctx.requestedInternalFSMode, ctx.requestedClientFSMode, wasFullscreenLayoutHandled);
    }

    // recheck idle inhibitors
    Input::mgr()->recheckIdleInhibitorStatus();
}

void CWindowLifecycle::mapSettleFullscreenAndPointer(PHLWINDOW window, Desktop::View::SWindowMapContext& ctx) {
    // avoid this window being visible if it's not the current covering FS window in workspace
    if (ctx.workspace && Fullscreen::controller()->hasFullscreen(ctx.workspace) && Fullscreen::controller()->getFullscreenWindow(ctx.workspace, true) != window &&
        !window->m_target->floating()) {
        window->m_fullscreenPolicy->setAllowedOverFullscreen(false);
        window->updateFullscreenInputState();
        window->m_presentation->alpha(Desktop::View::WINDOW_ALPHA_FULLSCREEN)->setValueAndWarp(0.f);
    }

    if (Seat::mgr()->m_mouse.expired() || !Input::mgr()->isConstrained())
        Input::mgr()->sendMotionEventsToFocused();
}
