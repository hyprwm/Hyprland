#include "PropRefresher.hpp"
#include "../../../desktop/view/window/WindowPresentation.hpp"

#include "../../../eventLoop/EventLoopManager.hpp"
#include "../../../input/InputManager.hpp"
#include "../../../render/Renderer.hpp"
#include "../../../render/decorations/CHyprGroupBarDecoration.hpp"
#include "../../../layout/supplementary/WorkspaceAlgoMatcher.hpp"
#include "../../../layout/LayoutManager.hpp"
#include "../../../layout/space/Space.hpp"
#include "../../../desktop/rule/Engine.hpp"
#include "../../../desktop/state/GlobalWindowController.hpp"
#include "../../../state/MonitorState.hpp"
#include "../../../state/workspace/PlacementController.hpp"
#include "../../../state/workspace/State.hpp"

#include "../../shared/monitor/MonitorRuleManager.hpp"
#include "../../shared/inotify/ConfigWatcher.hpp"
#include "../../../event/EventBus.hpp"
#include "../../../desktop/view/window/Window.hpp"
#include "../../../desktop/state/WindowState.hpp"
#include <algorithm>

using namespace Config;
using namespace Config::Supplementary;

UP<CPropRefresher>& Supplementary::refresher() {
    static UP<CPropRefresher> p;
    return p;
}

void CPropRefresher::scheduleRefresh(PropRefreshBits prop) {

    m_propsTripped |= prop;

    if (!m_scheduled && EventLoop::mgr()) {
        m_scheduledRefreshSeq = EventLoop::mgr()->doLater([this, weak = WP<CPropRefresher>{refresher()}] {
            if (!weak)
                return;
            refreshProp(true);
        });

        m_scheduled = true;
    }
}

int CPropRefresher::executeScheduledRefreshImmediately() {

    if (!m_scheduled || m_scheduledRefreshSeq == 0)
        return 1;

    EventLoop::mgr()->removeDoLater(m_scheduledRefreshSeq);
    // m_scheduledRefreshSeq must be reset back to 0 during refreshProp() call
    refreshProp(false);
    return 0;
}

void CPropRefresher::refreshProp(const bool execdAsScheduled) {

    static auto PZOOMFACTOR  = CConfigValue<Config::FLOAT>("cursor:zoom_factor");
    static auto PBLURENABLED = CConfigValue<Config::BOOL>("decoration:blur:enabled");

    if (m_propsTripped & REFRESH_INPUT_DEVICES) {
        Input::mgr()->setKeyboardLayout();     // update kb layout
        Input::mgr()->setPointerConfigs();     // update mouse cfgs
        Input::mgr()->setTouchDeviceConfigs(); // update touch device cfgs
        Input::mgr()->setTabletConfigs();      // update tablets
        Input::mgr()->setTabletToolConfigs();  // update tablettools
    }

    if (m_propsTripped & REFRESH_SCREEN_SHADER) {
        Render::renderer()->m_reloadScreenShader = true;
        for (auto const& m : State::monitorState()->monitors()) {
            if (!m)
                continue;

            Render::renderer()->damageMonitor(m);
        }
    }

    if (m_propsTripped & REFRESH_BLUR_FB) {
        Render::renderer()->refreshBlurProvider();

        for (auto const& m : State::monitorState()->monitors()) {
            if (!m || m->m_transformedSize.x <= 0 || m->m_transformedSize.y <= 0)
                continue;

            m->resources()->refreshBlurFB();

            if (*PBLURENABLED) {
                m->m_blurFBDirty     = true;
                m->m_forceFullFrames = std::max(m->m_forceFullFrames, 2);
                m->scheduleFrame();
            }
        }
    }

    if (m_propsTripped & REFRESH_WINDOW_STATES) {
        Desktop::Rule::ruleEngine()->updateAllRules();

        for (auto const& w : Desktop::windowState()->windows())
            w->presentation().uncacheDecorations();

        for (const auto& ws : State::Workspace::state()->workspaces()) {
            if (!ws)
                continue;

            ws->updateWindows();
            ws->updateWindowData();
            ws->updateWindowDecos();
        }

        Desktop::globalWindowController()->updateAllWindowsDecorations();

        for (auto const& m : State::monitorState()->monitors()) {
            if (!m)
                continue;

            m->m_forceFullFrames = std::max(m->m_forceFullFrames, 2);
            Render::renderer()->damageMonitor(m);
            m->scheduleFrame();
        }
    }

    if (m_propsTripped & REFRESH_MONITOR_STATES) {
        Config::monitorRuleMgr()->scheduleReload();
        Config::monitorRuleMgr()->ensureVRR();

        for (const auto& m : State::monitorState()->monitors()) {
            if (!m)
                continue;

            Layout::mgr()->recalculateMonitor(m);
        }

        State::Workspace::placementController()->ensurePersistentWorkspacesPresent(
            nullptr, [](PHLWORKSPACE ws, PHLMONITOR mon, bool noWarp) { State::Workspace::placementController()->moveWorkspaceToMonitor(ws, mon, noWarp); });
    }

    if (m_propsTripped & REFRESH_LAYOUTS) {
        Layout::Supplementary::algoMatcher()->updateWorkspaceLayouts();

        for (auto const& m : State::monitorState()->monitors()) {
            Layout::mgr()->recalculateMonitor(m);
            Render::renderer()->damageMonitor(m);
        }
    }

    if (m_propsTripped & REFRESH_CURSOR_ZOOMS) {
        for (auto const& m : State::monitorState()->monitors()) {
            *(m->m_cursorZoom) = *PZOOMFACTOR;
            Render::renderer()->damageMonitor(m);
        }
    }

    if (m_propsTripped & REFRESH_CONFIG_WATCHER)
        Config::watcher()->update();

    if (m_propsTripped & REFRESH_GRADIENTS_GROUPBAR)
        refreshGroupBarGradients();

    m_scheduled           = false;
    m_scheduledRefreshSeq = 0;
    m_propsTripped        = 0;

    Event::bus()->m_events.config.props_refreshed.emit(execdAsScheduled);
}
