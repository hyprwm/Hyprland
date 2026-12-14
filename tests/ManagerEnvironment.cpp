#include <helpers/memory/ManagerRegistry.hpp>

#include <animation/AnimationManager.hpp>
#include <config/shared/actions/ConfigActions.hpp>
#include <config/shared/animation/AnimationTree.hpp>
#include <config/shared/inotify/ConfigWatcher.hpp>
#include <config/shared/monitor/MonitorRuleManager.hpp>
#include <config/shared/workspace/WorkspaceRuleManager.hpp>
#include <config/supplementary/executor/Executor.hpp>
#include <config/supplementary/propRefresher/PropRefresher.hpp>
#include <debug/Overlay.hpp>
#include <desktop/history/WindowHistoryTracker.hpp>
#include <desktop/history/WorkspaceHistoryTracker.hpp>
#include <desktop/state/FadingOutState.hpp>
#include <desktop/state/FloatState.hpp>
#include <desktop/state/GlobalWindowController.hpp>
#include <desktop/state/LayerState.hpp>
#include <desktop/state/OtherViewState.hpp>
#include <desktop/state/ViewState.hpp>
#include <desktop/state/WindowState.hpp>
#include <errorOverlay/Overlay.hpp>
#include <event/EventBus.hpp>
#include <eventLoop/EventLoopManager.hpp>
#include <fullscreen/FullscreenController.hpp>
#include <hotkeys/Manager.hpp>
#include <hyprtoolkit/Host.hpp>
#include <input/UnifiedWorkspaceSwipeGesture.hpp>
#include <input/trackpad/TrackpadGestures.hpp>
#include <keybinds/Manager.hpp>
#include <keybinds/Resolver.hpp>
#include <layout/supplementary/WorkspaceAlgoMatcher.hpp>
#include <notification/NotificationOverlay.hpp>
#include <pointer/PointerController.hpp>
#include <pointer/PointerManager.hpp>
#include <pointer/cursor/CursorShapeOverrideController.hpp>
#include <render/decorations/ToolkitDecorationController.hpp>
#include <state/MonitorLayoutController.hpp>
#include <state/MonitorPositionController.hpp>
#include <state/MonitorState.hpp>
#include <state/workspace/LifecyclePolicyAdapter.hpp>
#include <state/workspace/PlacementController.hpp>
#include <state/workspace/Resolver.hpp>
#include <state/workspace/State.hpp>

#include <gtest/gtest.h>

using namespace Core;

// Fixtures that need these create their own, with a real wayland display.
using FixtureManagers = CManagerStage<SEmptyManagerStage, SManaged<&EventLoop::mgr>>;

// The managers that don't need a running compositor, available to every test.
using HeadlessManagers = CManagerStage<FixtureManagers,                                  //
                                       SManaged<&Event::bus>,                            //
                                       SManaged<&Keybinds::mgr>,                         //
                                       SManaged<&Keybinds::resolver>,                    //
                                       SManaged<&Animation::mgr>,                        //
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
                                       SManaged<&Config::Actions::state>,                //
                                       SManaged<&Config::animationTree>,                 //
                                       SManaged<&Config::Supplementary::refresher>,      //
                                       SManaged<&Layout::Supplementary::algoMatcher>,    //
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
                                       SManaged<&Pointer::mgr>                           //
                                       >;

class CManagerEnvironment : public ::testing::Environment {
  public:
    void SetUp() override {
        HeadlessManagers::createAll();
    }

    void TearDown() override {
        HeadlessManagers::destroyAll();
    }
};

static const auto* const ENVIRONMENT = ::testing::AddGlobalTestEnvironment(new CManagerEnvironment);
