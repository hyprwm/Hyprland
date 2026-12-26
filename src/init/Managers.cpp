#include "Managers.hpp"

#include "../Compositor.hpp"
#include "../helpers/memory/ManagerRegistry.hpp"

#include "../anr/ANRManager.hpp"
#include "../animation/AnimationManager.hpp"
#include "../bell/BellPlayer.hpp"
#include "../config/ConfigManager.hpp"
#include "../config/shared/animation/AnimationTree.hpp"
#include "../config/shared/inotify/ConfigWatcher.hpp"
#include "../config/shared/monitor/MonitorRuleManager.hpp"
#include "../config/shared/workspace/WorkspaceRuleManager.hpp"
#include "../config/supplementary/executor/Executor.hpp"
#include "../config/supplementary/propRefresher/PropRefresher.hpp"
#include "../debug/Overlay.hpp"
#include "../desktop/history/WindowHistoryTracker.hpp"
#include "../desktop/history/WorkspaceHistoryTracker.hpp"
#include "../desktop/state/FadingOutState.hpp"
#include "../desktop/state/FloatState.hpp"
#include "../desktop/state/GlobalWindowController.hpp"
#include "../desktop/state/LayerState.hpp"
#include "../desktop/state/OtherViewState.hpp"
#include "../desktop/state/ViewState.hpp"
#include "../desktop/state/WindowState.hpp"
#include "../errorOverlay/Overlay.hpp"
#include "../event/EventBus.hpp"
#include "../eventLoop/EventLoopManager.hpp"
#include "../fullscreen/FullscreenController.hpp"
#include "../hotkeys/Manager.hpp"
#include "../hyprtoolkit/Host.hpp"
#include "../input/InputManager.hpp"
#include "../input/UnifiedWorkspaceSwipeGesture.hpp"
#include "../input/trackpad/TrackpadGestures.hpp"
#include "../ipc/s1/S1.hpp"
#include "../ipc/s2/S2.hpp"
#include "../keybinds/Manager.hpp"
#include "../keybinds/Resolver.hpp"
#include "../layout/LayoutManager.hpp"
#include "../layout/supplementary/WorkspaceAlgoMatcher.hpp"
#include "../nag/DonationNagManager.hpp"
#include "../nag/VersionKeeperManager.hpp"
#include "../nag/WelcomeManager.hpp"
#include "../notification/NotificationOverlay.hpp"
#include "../permissions/DynamicPermissionManager.hpp"
#include "../plugins/HookSystem.hpp"
#include "../plugins/PluginSystem.hpp"
#include "../pointer/PointerController.hpp"
#include "../pointer/PointerManager.hpp"
#include "../pointer/cursor/CursorManager.hpp"
#include "../pointer/cursor/CursorShapeOverrideController.hpp"
#include "../protocols/frontend/ProtocolManager.hpp"
#include "../render/AsyncResourceGatherer.hpp"
#include "../render/GLRenderer.hpp"
#include "../render/OpenGL.hpp"
#include "../render/decorations/DecorationPositioner.hpp"
#include "../render/decorations/ToolkitDecorationController.hpp"
#include "../screenshare/ScreenshareManager.hpp"
#include "../seat/SeatManager.hpp"
#include "../sessionLock/SessionLockManager.hpp"
#include "../state/FallbackState.hpp"
#include "../state/MonitorLayoutController.hpp"
#include "../state/MonitorPositionController.hpp"
#include "../state/MonitorState.hpp"
#include "../state/workspace/LifecyclePolicyAdapter.hpp"
#include "../state/workspace/PlacementController.hpp"
#include "../state/workspace/Resolver.hpp"
#include "../state/workspace/State.hpp"
#include "../token/TokenManager.hpp"
#include "../xwayland/XWayland.hpp"
#include "../pointer/cursor/CursorVisibilityController.hpp"
#include "../core/Display.hpp"
#include "../lifecycle/WindowLifecycle.hpp"
#include "../lifecycle/LayerLifecycle.hpp"
#include "../lifecycle/PopupLifecycle.hpp"

#include <cstdlib>

using namespace Core;

template <>
struct Core::SManagerDependencies<Hyprgraphics::CAsyncResourceGatherer> {
    using Type = STypeList<>;
};

struct SEventLoopFactory {
    static UP<EventLoop::CEventLoopManager> create() {
        // config verification runs without a wayland display
        if (!Core::display())
            return nullptr;

        return makeUnique<EventLoop::CEventLoopManager>(Core::display()->display(), Core::display()->loop());
    }
};

struct SConfigManagerFactory {
    static UP<Config::IConfigManager> create() {
        auto mgr = Config::createConfigManager();
        if (!mgr)
            exit(1);

        return mgr;
    }
};

struct SRendererFactory {
    static UP<Render::IHyprRenderer> create() {
        return makeUnique<Render::GL::CHyprGLRenderer>();
    }
};

struct SXWaylandFactory {
    static UP<XWayland::CXWayland> create() {
        return makeUnique<XWayland::CXWayland>(compositor()->m_wantsXwayland);
    }
};

// Each list is in the order the managers were historically created in. The registry only reorders
// it when a declared dependency requires that.
using PriorityStage = CManagerStage<SEmptyManagerStage,                               //
                                    SManaged<&Event::bus>,                            //
                                    SManaged<&IPC::Socket2::sock>,                    // first to listen on the bus, so events go out before anything reacts to them
                                    SManaged<&EventLoop::mgr, SEventLoopFactory>,     //
                                    SManaged<&Keybinds::mgr>,                         //
                                    SManaged<&Keybinds::resolver>,                    //
                                    SManaged<&Animation::mgr>,                        //
                                    SManaged<&Permissions::mgr>,                      //
                                    SManaged<&State::monitorState>,                   //
                                    SManaged<&State::Workspace::lifecyclePolicy>,     //
                                    SManaged<&State::Workspace::state>,               //
                                    SManaged<&State::Workspace::placementController>, //
                                    SManaged<&State::Workspace::resolver>,            //
                                    SManaged<&State::monitorLayoutController>,        //
                                    SManaged<&State::monitorPositionController>,      //
                                    SManaged<&Config::watcher>,                       //
                                    SManaged<&Config::workspaceRuleMgr>,              //
                                    SManaged<&Config::monitorRuleMgr>,                //
                                    SManaged<&Config::animationTree>,                 //
                                    SManaged<&Config::Supplementary::refresher>,      //
                                    SManaged<&Layout::Supplementary::algoMatcher>,    //
                                    SManaged<&Layout::mgr>,                           //
                                    SManaged<&Token::mgr>,                            //
                                    SManaged<&Config::Supplementary::executor>,       //
                                    SManaged<&Desktop::History::windowTracker>,       //
                                    SManaged<&Desktop::History::workspaceTracker>,    //
                                    SManaged<&Desktop::windowState>,                  //
                                    SManaged<&Desktop::layerState>,                   //
                                    SManaged<&Desktop::fadingOutState>,               //
                                    SManaged<&Desktop::otherViewState>,               //
                                    SManaged<&Desktop::viewState>,                    //
                                    SManaged<&Desktop::floatState>,                   //
                                    SManaged<&Desktop::globalWindowController>,       //
                                    SManaged<&Fullscreen::controller>,                //
                                    SManaged<&Lifecycle::windowLifecycle>,            //
                                    SManaged<&Lifecycle::layerLifecycle>,             //
                                    SManaged<&Lifecycle::popupLifecycle>,             //
                                    SManaged<&Input::Trackpad::gestures>,             //
                                    SManaged<&Input::workspaceSwipe>,                 //
                                    SManaged<&Hotkeys::mgr>,                          //
                                    SManaged<&Toolkit::host>,                         //
                                    SManaged<&Toolkit::decorations>,                  //
                                    SManaged<&ErrorOverlay::overlay>,                 //
                                    SManaged<&Notification::overlay>,                 //
                                    SManaged<&Debug::overlay>,                        //
                                    SManaged<&Pointer::Cursor::overrideController>,   //
                                    SManaged<&Pointer::pointerController>,            //
                                    SManaged<&Config::mgr, SConfigManagerFactory>,    //
                                    SManaged<&Pointer::mgr>,                          //
                                    SManaged<&Render::asyncResourceGatherer>          //
                                    >;

using NormalStage = CManagerStage<PriorityStage,                                  //
                                  SManaged<&Render::GL::gl>,                      //
                                  SManaged<&Render::renderer, SRendererFactory>,  //
                                  SManaged<&Pointer::Cursor::visibility>,         //
                                  SManaged<&PROTO::mgr>,                          //
                                  SManaged<&Seat::mgr>,                           //
                                  SManaged<&SessionLock::mgr>,                    //
                                  SManaged<&State::fallbackState>,                //
                                  SManaged<&Screenshare::mgr>,                    //
                                  SManaged<&IPC::Socket1::sock>,                  //
                                  SManaged<&Input::mgr>,                          //
                                  SManaged<&Plugins::hookSystem>,                 //
                                  SManaged<&Plugins::system>,                     //
                                  SManaged<&Render::decorationPositioner>,        //
                                  SManaged<&Pointer::Cursor::mgr>,                //
                                  SManaged<&Nag::versionKeeper>,                  //
                                  SManaged<&Nag::donation>,                       //
                                  SManaged<&Nag::welcome>,                        //
                                  SManaged<&ANR::mgr>,                            //
                                  SManaged<&Bell::player>,                        //
                                  SManaged<&XWayland::xwayland, SXWaylandFactory> //
                                  >;

// If something exit()s without going through cleanup() (e.g. libseat's forked builtin seatd), static
// destruction would destroy the managers in an arbitrary order. Constructing every getter's storage
// before registering the handler guarantees it runs while all of them are still alive.
static void registerExitHandler() {
    static bool registered = false;
    if (registered)
        return;

    registered = true;

    PriorityStage::ensureStorage();
    NormalStage::ensureStorage();

    std::atexit([] { Managers::destroyAll(); });
}

void Managers::create(eManagersInitStage stage) {
    registerExitHandler();

    switch (stage) {
        case eManagersInitStage::STAGE_PRIORITY: PriorityStage::createAll(); break;
        case eManagersInitStage::STAGE_NORMAL: NormalStage::createAll(); break;
    }
}

void Managers::createForConfigVerification() {
    registerExitHandler();

    PriorityStage::createWithDeps<Config::IConfigManager>();
}

void Managers::destroyAll() {
    NormalStage::destroyAll();
    PriorityStage::destroyAll();
}
