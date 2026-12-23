#include "WindowLifecycle.hpp"

#include "../desktop/view/window/Window.hpp"
#include "../desktop/view/window/WindowBackend.hpp"
#include "../desktop/types/FullscreenTypes.hpp"
#include "../state/workspace/Target.hpp"
#include "../output/MonitorWindowTransaction.hpp"
#include "../desktop/view/window/WindowFullscreenPolicy.hpp"
#include "../desktop/view/window/WindowGroupMembership.hpp"
#include "../desktop/view/window/WindowSwallowController.hpp"
#include "../desktop/view/Group.hpp"
#include "../helpers/AsyncDialogBox.hpp"
#include "../desktop/view/window/WindowStateTracker.hpp"
#include "../config/shared/animation/AnimationTree.hpp"
#include "../render/decorations/DecorationPositioner.hpp"
#include "../desktop/state/WindowState.hpp"
#include "../desktop/state/FloatState.hpp"
#include "../desktop/state/FadingOutState.hpp"
#include "../desktop/state/WindowFadeout.hpp"
#include "../output/Damage.hpp"
#include "../desktop/view/window/WindowEffectsController.hpp"
#include "../desktop/view/window/WindowPresentation.hpp"
#include "../fullscreen/FullscreenController.hpp"
#include "../input/InputManager.hpp"
#include "../seat/SeatManager.hpp"
#include "../layout/LayoutManager.hpp"
#include "../layout/target/WindowTarget.hpp"
#include "../desktop/state/FocusState.hpp"
#include "../desktop/state/ViewState.hpp"
#include "../desktop/history/WindowHistoryTracker.hpp"
#include "../pointer/PointerManager.hpp"
#include "../desktop/view/LayerSurface.hpp"
#include "../protocols/platform/shell/LayerShell.hpp"
#include "../actions/Actions.hpp"
#include "../config/ConfigValue.hpp"
#include "../output/Monitor.hpp"
#include "../state/MonitorState.hpp"
#include "../state/workspace/State.hpp"
#include "../state/workspace/Resolver.hpp"
#include "../token/TokenManager.hpp"
#include "../event/EventBus.hpp"
#include "../state/workspace/PlacementController.hpp"

#include <algorithm>
#include <hyprutils/utils/ScopeGuard.hpp>

using namespace Lifecycle;

// what mapping a window decides along the way, shared between the map steps
struct CWindowLifecycle::SMapContext {
    PHLMONITOR                                 monitor;
    PHLWORKSPACE                               workspace;
    Desktop::View::SBackendTraits              traits;

    std::string                                requestedWorkspace;
    std::optional<State::Workspace::STarget>   requestedWorkspaceTarget;
    bool                                       workspaceSilent = false;
    bool                                       monitorSilent   = false;

    std::optional<Fullscreen::eFullscreenMode> requestedInternalFSMode;
    std::optional<Fullscreen::eFullscreenMode> requestedClientFSMode;
    std::optional<Fullscreen::SFullscreenMode> requestedFSState;
    MONITORID                                  requestedFSMonitor = MONITOR_INVALID;

    PHLWINDOW                                  focusedBefore;
    PHLWINDOW                                  forceFocus;
};

// what unmapping a window needs to remember along the way, shared between the unmap steps
struct CWindowLifecycle::SUnmapContext {
    std::optional<Vector2D>     pendingSize;

    bool                        wasFullscreen           = false;
    Fullscreen::SFullscreenMode fullscreenModes         = {};
    bool                        fullscreenLayoutHandled = false;
    bool                        wasFocused              = false;

    PHLMONITOR                  monitor;
    PHLWINDOW                   restoredSwallowWindow;
    PHLWINDOW                   nextInGroup;

    SP<Render::IFramebuffer>    monitorSnapshot;
    SP<Render::IFramebuffer>    workspaceSnapshot;
};

static void setVector2DAnimToMove(WP<Hyprutils::Animation::CBaseAnimatedVariable> pav) {
    if (!pav)
        return;

    CAnimatedVariable<Vector2D>* animvar = dc<CAnimatedVariable<Vector2D>*>(pav.get());
    animvar->setConfig(Config::animationTree()->getAnimationPropertyConfig("windowsMove"));

    if (animvar->m_Context.pWindow) {
        animvar->m_Context.pWindow->presentation().setAnimatingIn(false);

        if (!animvar->m_Context.pWindow->positionAnimation()->isBeingAnimated() && !animvar->m_Context.pWindow->sizeAnimation()->isBeingAnimated()) {
            animvar->m_Context.pWindow->effects().reset();
        }
    }
}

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

                if (const auto WINDOW = ref.lock())
                    destroy(WINDOW);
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

    SMapContext                         ctx;
    if (!mapResolveMonitor(window, ctx))
        return;

    mapBegin(window, ctx);
    mapApplyWorkspaceToken(window, ctx);
    mapReleaseButtonsAfterLayerFocus();
    mapInitialize(window, ctx);
    mapApplyStaticRules(window, ctx);
    mapRestrictRules(window);
    mapMoveToRequestedWorkspace(window, ctx);
    mapMoveToRequestedMonitor(window, ctx);
    mapAnnounce(window, ctx);
    mapInsertIntoLayout(window, ctx);
    mapSetupGeometry(window);
    mapPrepareFocus(window, ctx);
    mapTakeOverFullscreen(window, ctx);
    mapApplyInitialFocus(window, ctx);
    mapApplyInitialFullscreen(window, ctx);
    mapRefreshProperties(window);
    mapRestoreFocusIfSilent(window, ctx);
    mapStartAnimations(window, ctx);
    mapSettleFullscreenAndPointer(window, ctx);
    mapFinish(window, ctx);
}

void CWindowLifecycle::destroy(PHLWINDOW window) {
    LOG(Log::DEBUG, "{:c} destroyed, queueing.", window);

    window->m_stateTracker->stop();
    window->m_swallowing->onDestroy();

    if (window == Desktop::focusState()->window())
        Desktop::focusState()->resetWindowFocus();

    window->wlSurface()->unassign();

    window->m_backendListeners = {};

    Layout::mgr()->removeTarget(window->m_target);

    Desktop::windowState()->removeSafe(window);
}

void CWindowLifecycle::unmap(PHLWINDOW window) {
    const auto TRANSACTION = window->m_monitor ? WP<Monitor::CMonitorWindowTransaction>(window->m_monitor->m_windowTransaction) : nullptr;
    if (TRANSACTION)
        TRANSACTION->beginLayoutUpdate();
    const Hyprutils::Utils::CScopeGuard transactionGuard([TRANSACTION] {
        if (TRANSACTION)
            TRANSACTION->endLayoutUpdate();
    });

    SUnmapContext                       ctx;
    ctx.pendingSize = window->m_pendingGeometry.transform([](const auto& geometry) { return geometry.box.size(); });
    window->cancelPendingGeometry();
    window->m_geometryTransactionsBlocked = true;
    const Hyprutils::Utils::CScopeGuard geometryGuard([&window] { window->m_geometryTransactionsBlocked = false; });

    unmapCaptureState(window, ctx);
    if (!unmapBegin(window, ctx))
        return;

    unmapRememberFloatingSize(window, ctx);
    unmapExitFullscreen(window, ctx);
    unmapTakeCloseSnapshots(window, ctx);
    unmapReleaseFocus(window, ctx);
    unmapRemoveFromLayout(window);
    unmapMarkUnmapped(window);
    unmapRefocus(window, ctx);
    unmapAnimateOut(window, ctx);
    unmapRecheckIdleInhibitors();
    unmapFinish(window);
}

bool CWindowLifecycle::mapResolveMonitor(PHLWINDOW window, SMapContext& ctx) {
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

void CWindowLifecycle::mapBegin(PHLWINDOW window, SMapContext& ctx) {
    window->m_monitor   = ctx.monitor;
    window->m_workspace = ctx.workspace;
    window->m_isMapped  = true;
    window->m_presentation->setAnimatingIn(true);
    const auto METADATA = window->m_backend->metadata();
    ctx.traits          = window->m_backend->traits();
    window->m_metadata->initializeOnFirstMap(METADATA.title, METADATA.appID);
    window->m_state |= Desktop::View::WINDOW_STATE_FIRST_MAP;
}

void CWindowLifecycle::mapApplyWorkspaceToken(PHLWINDOW window, SMapContext& ctx) {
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

void CWindowLifecycle::mapReleaseButtonsAfterLayerFocus() {
    if (Input::mgr()->m_lastFocusOnLS) // waybar fix
        Input::mgr()->releaseAllMouseButtons();
}

void CWindowLifecycle::mapInitialize(PHLWINDOW window, SMapContext& ctx) {
    // registers the animated vars and stuff
    window->onMap();

    if (window->suggestsFloat()) {
        window->m_target->setFloatingInitial(true);
    }

    if (ctx.traits.suggestsNoInitialFocus)
        window->m_state |= Desktop::View::WINDOW_STATE_NO_INITIAL_FOCUS;

    // window rules
    const auto& PENDING_CLIENT_FS = window->m_fullscreenPolicy->pendingClientRequest();
    ctx.requestedClientFSMode     = PENDING_CLIENT_FS.mode;
    if (!ctx.requestedClientFSMode.has_value() && window->m_backend->isX11() && ctx.traits.fullscreen)
        ctx.requestedClientFSMode = Fullscreen::FSMODE_FULLSCREEN;
    ctx.requestedFSMonitor = PENDING_CLIENT_FS.monitor.value_or(MONITOR_INVALID);
}

void CWindowLifecycle::mapApplyStaticRules(PHLWINDOW window, SMapContext& ctx) {
    const bool recheck = window->m_ruleApplicator->readStaticRules();
    mapApplyPlacementRules(window, ctx);
    mapApplyWindowRules(window, ctx);
    if (recheck) {
        window->m_ruleApplicator->recheckStaticRules();
        mapApplyPlacementRules(window, ctx);
        mapApplyWindowRules(window, ctx);
    }
}

void CWindowLifecycle::mapApplyPlacementRules(PHLWINDOW window, SMapContext& ctx) {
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

void CWindowLifecycle::mapApplyWindowRules(PHLWINDOW window, SMapContext& ctx) {
    Desktop::View::SFullscreenRequestSuppression fullscreenSuppression;
    window->m_requestSuppression = {};

    window->m_target->setFloatingInitial(window->m_ruleApplicator->static_.floating.value_or(window->m_target->floating()));
    window->m_target->setPseudo(window->m_ruleApplicator->static_.pseudo.value_or(window->m_target->isPseudo()));
    if (window->m_ruleApplicator->static_.noInitialFocus.value_or(sc<bool>(window->m_state & Desktop::View::WINDOW_STATE_NO_INITIAL_FOCUS)))
        window->m_state |= Desktop::View::WINDOW_STATE_NO_INITIAL_FOCUS;
    else
        window->m_state &= ~Desktop::View::WINDOW_STATE_NO_INITIAL_FOCUS;

    window->setPinned(window->m_ruleApplicator->static_.pin.value_or(sc<bool>(window->m_state & Desktop::View::WINDOW_STATE_PINNED)));

    if (window->m_ruleApplicator->static_.fullscreenStateClient || window->m_ruleApplicator->static_.fullscreenStateInternal) {
        ctx.requestedFSState = Fullscreen::SFullscreenMode{
            .internal = sc<Fullscreen::eFullscreenMode>(window->m_ruleApplicator->static_.fullscreenStateInternal.value_or(0)),
            .client   = sc<Fullscreen::eFullscreenMode>(window->m_ruleApplicator->static_.fullscreenStateClient.value_or(0)),
        };
    }

    for (const auto& var : window->m_ruleApplicator->static_.suppressEvent) {
        if (var == "fullscreen")
            fullscreenSuppression.fullscreen = true;
        else if (var == "maximize")
            fullscreenSuppression.maximize = true;
        else if (var == "activate")
            window->m_requestSuppression.activate = true;
        else if (var == "activatefocus")
            window->m_requestSuppression.activateFocusOnly = true;
        else if (var == "fullscreenoutput")
            fullscreenSuppression.fullscreenOutput = true;
        else if (var == "x11configurerequest")
            window->m_requestSuppression.x11ConfigureRequest = true;
        else
            LOG(Log::ERR, "Error while parsing suppressevent windowrule: unknown event type {}", var);
    }
    window->m_fullscreenPolicy->setRequestSuppression(fullscreenSuppression);

    if (window->m_ruleApplicator->static_.fullscreen.value_or(false))
        ctx.requestedInternalFSMode = Fullscreen::FSMODE_FULLSCREEN;

    if (window->m_ruleApplicator->static_.maximize.value_or(false))
        ctx.requestedInternalFSMode = Fullscreen::FSMODE_MAXIMIZED;

    if (!window->m_ruleApplicator->static_.group.empty())
        window->m_grouping->applyRule(window->m_ruleApplicator->static_.group);

    if (window->m_ruleApplicator->static_.content)
        window->setContentType(sc<NContentType::eContentType>(window->m_ruleApplicator->static_.content.value()));

    if (window->m_ruleApplicator->static_.noCloseFor)
        window->m_closeableSince = Time::steadyNow() + std::chrono::milliseconds(window->m_ruleApplicator->static_.noCloseFor.value());
}

void CWindowLifecycle::mapRestrictRules(PHLWINDOW window) {
    // make it uncloseable if it's a Hyprland dialog
    // TODO: make some closeable?
    if (CAsyncDialogBox::isAsyncDialogBox(window->m_backend->pid()))
        window->m_closeableSince = Time::steadyNow() + std::chrono::years(10 /* Should be enough, no? */);

    // disallow tiled pinned
    if ((window->m_state & Desktop::View::WINDOW_STATE_PINNED) && !window->m_target->floating())
        window->setPinned(false);
}

void CWindowLifecycle::mapMoveToRequestedWorkspace(PHLWINDOW window, SMapContext& ctx) {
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
                        State::Workspace::placementController()->setSpecialWorkspace(pWorkspace->m_monitor.lock(), pWorkspace);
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

void CWindowLifecycle::mapMoveToRequestedMonitor(PHLWINDOW window, SMapContext& ctx) {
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

void CWindowLifecycle::mapAnnounce(PHLWINDOW window, SMapContext& ctx) {
    ctx.monitor = window->m_monitor.lock();

    window->syncInitialWorkspaceToken(window->m_workspace);

    window->m_swallowing->reserveCandidate();

    // emit before the layout might focus the window, so IPC doesn't see a focus event first
    Event::bus()->m_events.window.openEarly.emit(window);
}

void CWindowLifecycle::mapInsertIntoLayout(PHLWINDOW window, SMapContext& ctx) {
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

void CWindowLifecycle::mapSetupGeometry(PHLWINDOW window) {
    window->updateWindowData();

    if (window->m_target->floating()) {
        // all new floating windows are allowed over existing FS windows.
        window->m_fullscreenPolicy->setAllowedOverFullscreen(true);

        // set the pseudo size to the GOAL of our current size
        // because the windows are animated on RealSize
        window->m_target->setPseudoSize(window->size(Desktop::View::IGeometric::GEOMETRIC_GOAL));

        Desktop::windowState()->raise(window);
    } else {
        bool setPseudo = false;

        if (window->m_ruleApplicator->static_.size) {
            const auto COMPUTED = window->calculateExpression(*window->m_ruleApplicator->static_.size);
            if (!COMPUTED)
                LOG(Log::ERR, "failed to parse {} as an expression", window->m_ruleApplicator->static_.size->toString());
            else {
                setPseudo = true;
                window->m_target->setPseudoSize(*COMPUTED);
                window->setHidden(false);
            }
        }

        if (!setPseudo)
            window->m_target->setPseudoSize(window->size(Desktop::View::IGeometric::GEOMETRIC_GOAL) - Vector2D(10, 10));
    }
}

void CWindowLifecycle::mapPrepareFocus(PHLWINDOW window, SMapContext& ctx) {
    ctx.focusedBefore = Desktop::focusState()->window();

    if (window->m_ruleApplicator->allowsInput().valueOrDefault()) { // if default value wasn't set to false getPriority() would throw an exception
        window->m_ruleApplicator->noFocusOverride(Desktop::Types::COverridableVar(false, window->m_ruleApplicator->allowsInput().getPriority()));
        window->m_state &= ~Desktop::View::WINDOW_STATE_NO_INITIAL_FOCUS;
    }

    // check LS focus grab
    ctx.forceFocus          = Desktop::viewState()->query().forceFocus().runWindow();
    const auto PLSFROMFOCUS = Desktop::viewState()->query().type(Desktop::View::VIEW_TYPE_LAYER_SURFACE).surface(Desktop::focusState()->surface()).runLayer();
    if (PLSFROMFOCUS && PLSFROMFOCUS->m_layerSurface->m_current.keyboardInteractivity != ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE)
        window->m_state |= Desktop::View::WINDOW_STATE_NO_INITIAL_FOCUS;

    // emit the hook event here after basic stuff has been initialized
    // It must emit before FS operations so that window has decorations data
    Event::bus()->m_events.window.open.emit(window);
}

void CWindowLifecycle::mapTakeOverFullscreen(PHLWINDOW window, SMapContext& ctx) {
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

void CWindowLifecycle::mapApplyInitialFocus(PHLWINDOW window, SMapContext& ctx) {
    static auto PINACTIVEALPHA = CConfigValue<Config::FLOAT>("decoration:inactive_opacity");
    static auto PACTIVEALPHA   = CConfigValue<Config::FLOAT>("decoration:active_opacity");
    static auto PDIMSTRENGTH   = CConfigValue<Config::FLOAT>("decoration:dim_strength");

    if (!window->m_ruleApplicator->noFocus().valueOrDefault() && !(window->m_state & Desktop::View::WINDOW_STATE_NO_INITIAL_FOCUS) &&
        (!ctx.traits.overrideRedirect || ctx.traits.wantsFocus) && !ctx.workspaceSilent && !ctx.monitorSilent && (!ctx.forceFocus || ctx.forceFocus == window) &&
        !Input::mgr()->isConstrained()) {

        // don't steal pointer focus with X11 when buttons are held (e.g., during drags)
        // if the incoming window is an OR
        if (!window->m_backend->isX11() || !Input::mgr()->hasHeldButtons() || !ctx.traits.overrideRedirect)
            Desktop::focusState()->fullWindowFocus(window, Desktop::FOCUS_REASON_NEW_WINDOW);

        window->m_presentation->alpha(Desktop::View::WINDOW_ALPHA_ACTIVE)->setValueAndWarp(*PACTIVEALPHA);
        window->m_presentation->warpDimPercent(window->m_ruleApplicator->noDim().valueOrDefault() ? 0.F : *PDIMSTRENGTH);
    } else {
        window->m_presentation->alpha(Desktop::View::WINDOW_ALPHA_ACTIVE)->setValueAndWarp(*PINACTIVEALPHA);
        window->m_presentation->warpDimPercent(0.F);
    }
}

void CWindowLifecycle::mapApplyInitialFullscreen(PHLWINDOW window, SMapContext& ctx) {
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

void CWindowLifecycle::mapRefreshProperties(PHLWINDOW window) {
    window->updateSurfaceScaleTransformDetails(true);
    window->m_ruleApplicator->propertiesChanged(Desktop::Rule::RULE_PROP_ALL);
}

void CWindowLifecycle::mapRestoreFocusIfSilent(PHLWINDOW window, SMapContext& ctx) {
    if (ctx.workspaceSilent) {
        if (validMapped(ctx.focusedBefore)) {
            Desktop::focusState()->rawWindowFocus(ctx.focusedBefore, Desktop::FOCUS_REASON_NEW_WINDOW);
            ctx.focusedBefore->presentation().updateDecorations(); // need to for some reason i cba to find out why
        } else if (!ctx.focusedBefore)
            Desktop::focusState()->rawWindowFocus(nullptr, Desktop::FOCUS_REASON_NEW_WINDOW);
    }
}

void CWindowLifecycle::mapStartAnimations(PHLWINDOW window, SMapContext& ctx) {
    window->m_state &= ~Desktop::View::WINDOW_STATE_FIRST_MAP;
    window->m_fullscreenPolicy->consumePendingClientRequest();

    LOG(Log::DEBUG, "Map request dispatched, monitor {}, window pos: {:5j}, window size: {:5j}", ctx.monitor->m_name, window->position(Desktop::View::IGeometric::GEOMETRIC_GOAL),
        window->size(Desktop::View::IGeometric::GEOMETRIC_GOAL));

    // apply data from default decos. Borders, shadows.
    Render::decorationPositioner()->forceRecalcFor(window);
    window->m_presentation->updateDecorations();
    window->layoutTarget()->recalc();

    // do animations
    window->m_realPosition->setConfig(Config::animationTree()->getAnimationPropertyConfig("windowsIn"));
    window->m_realSize->setConfig(Config::animationTree()->getAnimationPropertyConfig("windowsIn"));
    window->m_presentation->alpha(Desktop::View::WINDOW_ALPHA_FADE)->setConfig(Config::animationTree()->getAnimationPropertyConfig("fadeIn"));
    window->m_presentation->applyAnimateIn();

    window->m_realPosition->setCallbackOnEnd(setVector2DAnimToMove);
    window->m_realSize->setCallbackOnEnd(setVector2DAnimToMove);

    // recalc the values for this window
    window->m_presentation->refreshValues();
}

void CWindowLifecycle::mapSettleFullscreenAndPointer(PHLWINDOW window, SMapContext& ctx) {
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

void CWindowLifecycle::mapFinish(PHLWINDOW window, SMapContext& ctx) {
    if (window->m_workspace)
        window->m_workspace->updateWindows();

    window->m_stateTracker->start();
    Event::bus()->m_events.window.openLate.emit(window);
    ctx.workspace->ready();
}

void CWindowLifecycle::unmapCaptureState(PHLWINDOW window, SUnmapContext& ctx) {
    LOG(Log::DEBUG, "{:c} unmapped", window);

    ctx.wasFullscreen           = Fullscreen::controller()->isFullscreen(window);
    ctx.fullscreenModes         = Fullscreen::controller()->getFullscreenModes(window);
    ctx.fullscreenLayoutHandled = ctx.wasFullscreen ? Fullscreen::controller()->layoutManagedFS(window) : false;
    ctx.wasFocused              = window == Desktop::focusState()->window();
}

bool CWindowLifecycle::unmapBegin(PHLWINDOW window, SUnmapContext& ctx) {
    if (!window->wlSurface()->exists() || !window->m_isMapped) {
        LOG(Log::WARN, "{} unmapped without being mapped??", window);
        return false;
    }

    ctx.monitor = window->m_monitor.lock();

    window->m_stateTracker->stop();
    window->m_events.unmap.emit();
    Event::bus()->m_events.window.close.emit(window);

    return true;
}

void CWindowLifecycle::unmapRememberFloatingSize(PHLWINDOW window, SUnmapContext& ctx) {
    if (window->m_target->floating() && !window->m_backend->isX11() && window->m_ruleApplicator->persistentSize().valueOrDefault()) {
        const auto SIZE = ctx.pendingSize.value_or(window->size(Desktop::View::IGeometric::GEOMETRIC_CURRENT));
        LOG(Log::DEBUG, "storing floating size {}x{} for window {}::{} on close", SIZE.x, SIZE.y, window->m_metadata->appID(), window->m_metadata->title());
        Desktop::floatState()->remember(window, SIZE);
    }
}

void CWindowLifecycle::unmapExitFullscreen(PHLWINDOW window, SUnmapContext& ctx) {
    const auto SWALLOW_UNMAP_RESULT = window->m_swallowing->onUnmap(ctx.wasFullscreen ? std::optional(ctx.fullscreenModes.internal) : std::nullopt, ctx.fullscreenLayoutHandled);
    ctx.restoredSwallowWindow       = SWALLOW_UNMAP_RESULT.restoredWindow;

    if (ctx.wasFullscreen) {
        if (SWALLOW_UNMAP_RESULT.transferredInternalFullscreen)
            Fullscreen::controller()->setFullscreenMode(window, std::nullopt, Fullscreen::FSMODE_NONE, std::nullopt, Fullscreen::FULLSCREEN_MUTATION_TRANSFER);
        else
            Fullscreen::controller()->setFullscreenMode(window, Fullscreen::FSMODE_NONE, Fullscreen::FSMODE_NONE);
    }
}

void CWindowLifecycle::unmapTakeCloseSnapshots(PHLWINDOW window, SUnmapContext& ctx) {
    // Null-buffer commits captured before the old surface state was replaced;
    // destroy-based unmaps can still capture the image here.
    window->captureCloseSnapshots();
    const auto SNAPSHOTS  = std::exchange(window->m_closeSnapshots, std::nullopt);
    ctx.monitorSnapshot   = SNAPSHOTS->monitor;
    ctx.workspaceSnapshot = SNAPSHOTS->workspace;
}

void CWindowLifecycle::unmapReleaseFocus(PHLWINDOW window, SUnmapContext& ctx) {
    ctx.nextInGroup = ctx.restoredSwallowWindow ? ctx.restoredSwallowWindow : [&window] -> PHLWINDOW {
        if (!window->m_grouping->group())
            return nullptr;

        // walk the history to find a suitable window
        const auto HISTORY = Desktop::History::windowTracker()->fullHistory();
        for (const auto& w : HISTORY | std::views::reverse) {
            if (!w || !w->m_isMapped || w == window->m_self)
                continue;

            if (!window->m_grouping->group()->has(w.lock()))
                continue;

            return w.lock();
        }

        return nullptr;
    }();

    if (ctx.wasFocused) {
        if (window == Desktop::focusState()->window())
            Desktop::focusState()->resetWindowFocus();

        Input::mgr()->releaseAllMouseButtons();
    }
}

void CWindowLifecycle::unmapRemoveFromLayout(PHLWINDOW window) {
    if (window->layoutTarget() == Layout::mgr()->dragController()->target())
        Layout::mgr()->endDragTarget();

    if (window->m_grouping->group())
        window->m_grouping->group()->remove(window, Math::DIRECTION_DEFAULT, Desktop::View::CGroup::REMOVE_FROM_GROUP_REASON_UNMAP_WINDOW);

    Layout::mgr()->removeTarget(window->m_target);
}

void CWindowLifecycle::unmapMarkUnmapped(PHLWINDOW window) {
    Monitor::Damage::window(window);

    // do this after onWindowRemoved because otherwise it'll think the window is invalid
    window->m_isMapped = false;
}

void CWindowLifecycle::unmapRefocus(PHLWINDOW window, SUnmapContext& ctx) {
    static auto PEXITRETAINSFS = CConfigValue<Config::INTEGER>("misc:exit_window_retains_fullscreen");

    // refocus on a new window if needed
    if (ctx.wasFocused) {
        static auto FOCUSONCLOSE = CConfigValue<Config::INTEGER>("input:focus_on_close");
        PHLWINDOW   candidate    = ctx.nextInGroup;

        if (!candidate) {
            if (*FOCUSONCLOSE == 1)
                candidate = (Desktop::viewState()->hitTest().windowAt(Pointer::mgr()->position(),
                                                                      Desktop::View::RESERVED_EXTENTS | Desktop::View::INPUT_EXTENTS | Desktop::View::ALLOW_FLOATING));
            else if (window->m_workspace) {
                const auto CAND = Layout::mgr()->getNextCandidate(window->m_workspace->space(), window->layoutTarget());
                if (CAND)
                    candidate = CAND->window();
            }
        }

        if (candidate && ctx.monitor && ctx.monitor->m_activeSpecialWorkspace && candidate->m_workspace != ctx.monitor->m_activeSpecialWorkspace)
            candidate = nullptr;

        LOG(Log::DEBUG, "On closed window, new focused candidate is {}", candidate);

        if (candidate != Desktop::focusState()->window() && candidate) {
            if (candidate == ctx.nextInGroup)
                Desktop::focusState()->rawWindowFocus(candidate, Desktop::FOCUS_REASON_UNMAP_GROUPED_WINDOW);
            else
                Desktop::focusState()->fullWindowFocus(candidate,
                                                       window->m_target->floating() ? Desktop::FOCUS_REASON_UNMAP_WINDOW_FLOATING : Desktop::FOCUS_REASON_UNMAP_WINDOW_TILING);

            if ((*PEXITRETAINSFS == 1 || (candidate != ctx.nextInGroup && *PEXITRETAINSFS == 3) || (candidate == ctx.nextInGroup && *PEXITRETAINSFS == 2)) && ctx.wasFullscreen)
                // set the candidate to the current window's FS state - use the current window's layoutAware FS behaviour
                Fullscreen::controller()->setFullscreenMode(candidate, ctx.fullscreenModes.internal, std::nullopt, ctx.fullscreenLayoutHandled);
        }

        if (!candidate && window->m_workspace && (window->m_workspace->getWindowCount() == 0 || ctx.monitor->m_activeSpecialWorkspace))
            Input::mgr()->refocus();

        Input::mgr()->sendMotionEventsToFocused();

        // CWindow::onUnmap will remove this window's active status, but we can't really do it above.
        if (window == Desktop::focusState()->window() || !Desktop::focusState()->window())
            Event::bus()->m_events.window.active.emit(window, Desktop::FOCUS_REASON_OTHER);
    } else {
        LOG(Log::DEBUG, "Unmapped was not focused, ignoring a refocus.");
    }
}

void CWindowLifecycle::unmapAnimateOut(PHLWINDOW window, SUnmapContext& ctx) {
    if (!window->m_backend->traits().suggestsNoBorder)                                      // don't animate out if they weren't animated in.
        *window->m_realPosition = window->m_realPosition->value() + Vector2D(0.01f, 0.01f); // it has to be animated, otherwise CesktopAnimationManager will ignore it

    const float FADEOUTALPHA = window->m_presentation->alphaValue(Desktop::View::WINDOW_ALPHA_FADE) * window->m_presentation->alphaValue(Desktop::View::WINDOW_ALPHA_FULLSCREEN) *
        window->m_presentation->alphaValue(Desktop::View::WINDOW_ALPHA_LAYOUT);

    // FIXME: this shouldn't be needed but it is because style is decided by the fuckin anim from this
    window->m_realPosition->setConfig(Config::animationTree()->getAnimationPropertyConfig("windowsOut"));
    window->m_realSize->setConfig(Config::animationTree()->getAnimationPropertyConfig("windowsOut"));
    window->m_presentation->alpha(Desktop::View::WINDOW_ALPHA_FADE)->setConfig(Config::animationTree()->getAnimationPropertyConfig("fadeOut"));

    Desktop::fadingOutState()->add(Desktop::CWindowFadeout::create(window, ctx.monitorSnapshot, FADEOUTALPHA, ctx.workspaceSnapshot));
}

void CWindowLifecycle::unmapRecheckIdleInhibitors() {
    // recheck idle inhibitors
    Input::mgr()->recheckIdleInhibitorStatus();
}

void CWindowLifecycle::unmapFinish(PHLWINDOW window) {
    // force report all sizes (QT sometimes has an issue with this)
    if (window->m_workspace)
        window->m_workspace->forceReportSizesToWindows();

    // update lastwindow after focus
    window->onUnmap();
}
