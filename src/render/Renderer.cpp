#include "Renderer.hpp"
#include "../desktop/view/Subsurface.hpp"
#include "SurfaceDamage.hpp"
#include "../Compositor.hpp"
#include "../helpers/math/Math.hpp"
#include <algorithm>
#include <aquamarine/output/Output.hpp>
#include <cmath>
#include <cstring>
#include <drm_mode.h>
#include <filesystem>
#include "../config/ConfigValue.hpp"
#include "../config/ConfigManager.hpp"
#include "../pointer/cursor/CursorManager.hpp"
#include "../pointer/PointerManager.hpp"
#include "../input/InputManager.hpp"
#include "../animation/AnimationManager.hpp"
#include "../fullscreen/FullscreenController.hpp"
#include "../screenshare/ScreenshareManager.hpp"
#include "../desktop/view/window/Window.hpp"
#include "../desktop/view/window/WindowEffectsController.hpp"
#include "../desktop/view/window/WindowPresentation.hpp"
#include "../desktop/view/LayerSurface.hpp"
#include "../desktop/view/GlobalViewMethods.hpp"
#include "../desktop/state/FocusState.hpp"
#include "../desktop/state/FadingOutState.hpp"
#include "../protocols/SessionLock.hpp"
#include "../protocols/LayerShell.hpp"
#include "../protocols/PresentationTime.hpp"
#include "../protocols/core/DataDevice.hpp"
#include "../protocols/core/Compositor.hpp"
#include "../protocols/DRMSyncobj.hpp"
#include "../protocols/LinuxDMABUF.hpp"
#include "../protocols/InputCapture.hpp"
#include "../errorOverlay/Overlay.hpp"
#include "../debug/Overlay.hpp"
#include "../notification/NotificationOverlay.hpp"
#include "../layout/LayoutManager.hpp"
#include "../layout/space/Space.hpp"
#include "../i18n/Engine.hpp"
#include "../desktop/DesktopTypes.hpp"
#include "../event/EventBus.hpp"
#include "../helpers/CursorShapes.hpp"
#include "../helpers/MainLoopExecutor.hpp"
#include "../output/Monitor.hpp"
#include "../output/OutputCommitCoordinator.hpp"
#include "../output/MonitorWindowTransaction.hpp"
#include "../state/MonitorState.hpp"
#include "../state/workspace/State.hpp"
#include "macros.hpp"
#include "pass/TexPassElement.hpp"
#include "pass/ClearPassElement.hpp"
#include "pass/RectPassElement.hpp"
#include "pass/RendererHintsPassElement.hpp"
#include "pass/SurfacePassElement.hpp"
#include "pass/BackdropScopePassElement.hpp"
#include "scene/MonitorScene.hpp"
#include "scene/SceneSelection.hpp"
#include "SceneResources.hpp"
#include "../debug/log/Logger.hpp"
#include "../protocols/ColorManagement.hpp"
#include "../protocols/types/ContentType.hpp"
#include "AsyncResourceGatherer.hpp"
#include "ElementRenderer.hpp"
#include "Framebuffer.hpp"
#include "OpenGL.hpp"
#include "Texture.hpp"
#include "./pass/PreBlurElement.hpp"
#include "../protocols/types/SurfaceState.hpp"
#include "types.hpp"
#include <hyprgraphics/color/Color.hpp>
#include <hyprutils/math/Mat3x3.hpp>
#include <hyprutils/math/Region.hpp>
#include <hyprutils/math/Vector2D.hpp>
#include <hyprutils/memory/SharedPtr.hpp>
#include <hyprutils/memory/UniquePtr.hpp>
#include <optional>
#include <pango/pangocairo.h>
#include <type_traits>
#include <unordered_map>

#include <hyprutils/utils/ScopeGuard.hpp>
#include <random>
using namespace Hyprutils::Utils;
using namespace Hyprutils::OS;
using enum NContentType::eContentType;
using namespace NColorManagement;
using namespace Desktop::View;
using namespace Render;

UP<IHyprRenderer>& Render::renderer() {
    static UP<IHyprRenderer> p;
    return p;
}

extern "C" {
#include <xf86drm.h>
}

static int cursorTicker(void* data) {
    Render::renderer()->ensureCursorRenderingMode();
    wl_event_source_timer_update(Render::renderer()->m_cursorTicker, 500);
    return 0;
}

IHyprRenderer::IHyprRenderer() {
    m_globalTimer.reset();

    if (Core::compositor()->m_aqBackend->hasSession()) {
        size_t drmDevices = 0;
        for (auto const& dev : Core::compositor()->m_aqBackend->session->sessionDevices) {
            const auto DRMV = drmGetVersion(dev->fd);
            if (!DRMV)
                continue;
            drmDevices++;
            std::string name = std::string{DRMV->name, DRMV->name_len};
            std::ranges::transform(name, name.begin(), tolower);

            if (name.contains("nvidia"))
                m_nvidia = true;
            else if (name.contains("i915"))
                m_intel = true;

            LOG(Log::DEBUG, "DRM driver information: {} v{}.{}.{} from {} description {}", name, DRMV->version_major, DRMV->version_minor, DRMV->version_patchlevel,
                std::string{DRMV->date, DRMV->date_len}, std::string{DRMV->desc, DRMV->desc_len});

            drmFreeVersion(DRMV);
        }
        m_mgpu = drmDevices > 1;
    } else {
        LOG(Log::DEBUG, "Aq backend has no session, omitting full DRM node checks");

        const auto DRMV = drmGetVersion(Core::compositor()->m_drm.fd);

        if (DRMV) {
            std::string name = std::string{DRMV->name, DRMV->name_len};
            std::ranges::transform(name, name.begin(), tolower);

            if (name.contains("nvidia"))
                m_nvidia = true;
            else if (name.contains("i915"))
                m_intel = true;

            LOG(Log::DEBUG, "Primary DRM driver information: {} v{}.{}.{} from {} description {}", name, DRMV->version_major, DRMV->version_minor, DRMV->version_patchlevel,
                std::string{DRMV->date, DRMV->date_len}, std::string{DRMV->desc, DRMV->desc_len});
        } else {
            LOG(Log::DEBUG, "No primary DRM driver information found");
        }

        drmFreeVersion(DRMV);
    }

    if (m_nvidia)
        LOG(Log::WARN, "NVIDIA detected, please remember to follow nvidia instructions on the wiki");

    // cursor hiding stuff

    m_listeners.keyboardKey = Event::bus()->m_events.input.keyboard.key.listen([this](IKeyboard::SKeyEvent e, Event::SCallbackInfo&) {
        if (m_cursorHiddenConditions.hiddenOnKeyboard)
            return;

        m_cursorHiddenConditions.hiddenOnKeyboard = true;
        ensureCursorRenderingMode();
    });

    m_listeners.mouseMove = Event::bus()->m_events.input.mouse.move.listen([this](Vector2D pos, Event::SCallbackInfo&) {
        if (!m_cursorHiddenConditions.hiddenOnKeyboard && m_cursorHiddenConditions.hiddenOnTouch == Input::mgr()->m_lastInputTouch &&
            m_cursorHiddenConditions.hiddenOnTablet == Input::mgr()->m_lastInputTablet && !m_cursorHiddenConditions.hiddenOnTimeout)
            return;

        m_cursorHiddenConditions.hiddenOnKeyboard = false;
        m_cursorHiddenConditions.hiddenOnTimeout  = false;
        m_cursorHiddenConditions.hiddenOnTouch    = Input::mgr()->m_lastInputTouch;
        m_cursorHiddenConditions.hiddenOnTablet   = Input::mgr()->m_lastInputTablet;
        ensureCursorRenderingMode();
    });

    m_listeners.monitorFocused = Event::bus()->m_events.monitor.focused.listen([this](PHLMONITOR mon) {
        EventLoop::mgr()->doLater([this]() {
            if (!ErrorOverlay::overlay()->active())
                return;
            for (auto& m : State::monitorState()->monitors()) {
                arrangeLayersForMonitor(m->m_id);
            }
        });
    });

    m_listeners.windowUpdateRules = Event::bus()->m_events.window.updateRules.listen([this](PHLWINDOW window) {
        if (window->m_ruleApplicator->renderUnfocused().valueOrDefault())
            addWindowToRenderUnfocused(window);
    });

    m_cursorTicker = wl_event_loop_add_timer(Core::compositor()->m_wlEventLoop, cursorTicker, nullptr);
    wl_event_source_timer_update(m_cursorTicker, 500);

    m_renderUnfocusedTimer = makeShared<EventLoop::CEventLoopTimer>(
        std::nullopt,
        [this](SP<EventLoop::CEventLoopTimer> self, void* data) {
            static auto PFPS = CConfigValue<Config::INTEGER>("misc:render_unfocused_fps");

            if (m_renderUnfocused.empty())
                return;

            bool dirty = false;
            for (auto& w : m_renderUnfocused) {
                if (!w) {
                    dirty = true;
                    continue;
                }

                // windows can pass shouldRenderWindow and still be skipped at alpha 0 (e.g. inactive group members)
                if (!w->wlSurface() || !w->wlSurface()->resource() || (shouldRenderWindow(w.lock()) && w->presentation().renderPresentation().alphaVisible))
                    continue;

                w->wlSurface()->resource()->breadthfirst(
                    [](SP<CWLSurfaceResource> surf, const Vector2D& offset, void* data) {
                        surf->m_stateQueue.unlockFirst(LOCK_REASON_FENCE | LOCK_REASON_FIFO | LOCK_REASON_TIMER);
                        surf->presentFeedback(Time::steadyNow(), Desktop::focusState()->monitor(), true);
                    },
                    nullptr);
            }

            if (dirty)
                std::erase_if(m_renderUnfocused, [](const auto& e) { return !e || !e->m_ruleApplicator->renderUnfocused().valueOr(false); });

            if (!m_renderUnfocused.empty())
                m_renderUnfocusedTimer->updateTimeout(std::chrono::milliseconds(1000 / *PFPS));
        },
        nullptr);

    EventLoop::mgr()->addTimer(m_renderUnfocusedTimer);
}

IHyprRenderer::~IHyprRenderer() {
    if (m_cursorTicker)
        wl_event_source_remove(m_cursorTicker);
}

WP<Render::GL::CHyprOpenGLImpl> IHyprRenderer::glBackend() {
    return Render::GL::gl();
}

bool IHyprRenderer::shouldRenderWindow(PHLWINDOW pWindow, PHLMONITOR pMonitor) {
    if (!pWindow->presentation().visibleOnMonitor(pMonitor))
        return false;

    const auto PWINDOWWORKSPACE = pWindow->presentation().workspace();
    const auto PWINDOWMONITOR   = pWindow->presentation().monitor();
    if (!PWINDOWWORKSPACE)
        return false;

    if (pWindow->m_state & WINDOW_STATE_PINNED)
        return true;

    // if the window is being moved to a workspace that is not invisible, and the alpha is > 0.F, render it.
    if (pWindow->presentation().movingFromMonitor() && pWindow->presentation().alpha(WINDOW_ALPHA_MOVE_TO_WORKSPACE)->isBeingAnimated() &&
        pWindow->presentation().alphaValue(WINDOW_ALPHA_MOVE_TO_WORKSPACE) > 0.F && !PWINDOWWORKSPACE->visible())
        return true;

    if (PWINDOWWORKSPACE && PWINDOWWORKSPACE->m_monitor == pMonitor) {
        if (PWINDOWWORKSPACE->m_renderOffset->isBeingAnimated() || PWINDOWWORKSPACE->m_alpha->isBeingAnimated() || PWINDOWWORKSPACE->m_forceRendering)
            return true;

        // if hidden behind fullscreen
        if (Fullscreen::controller()->getPresentedFullscreenWindow(PWINDOWWORKSPACE) && !Fullscreen::controller()->isAllowedOverPresentedFullscreen(pWindow) &&
            pWindow->presentation().alphaValue(WINDOW_ALPHA_FADE) * pWindow->presentation().alphaValue(WINDOW_ALPHA_FULLSCREEN) == 0)
            return false;

        if (!PWINDOWWORKSPACE->m_renderOffset->isBeingAnimated() && !PWINDOWWORKSPACE->m_alpha->isBeingAnimated() && !PWINDOWWORKSPACE->visible())
            return false;
    }

    if (PWINDOWMONITOR == pMonitor)
        return true;

    if (!PWINDOWWORKSPACE->visible() && PWINDOWMONITOR != pMonitor)
        return false;

    // if not, check if it maybe is active on a different monitor.
    if (PWINDOWWORKSPACE->visible() && pWindow->isFloating() /* tiled windows can't be multi-ws */)
        return !Fullscreen::controller()->isPresentedFullscreen(pWindow); // Do not draw fullscreen windows on other monitors

    if (pMonitor->m_activeSpecialWorkspace == PWINDOWWORKSPACE)
        return true;

    // if window is tiled and it's flying in, don't render on other mons (for slide)
    if (!pWindow->isFloating() && pWindow->positionAnimation()->isBeingAnimated() && pWindow->presentation().animatingIn() && PWINDOWMONITOR != pMonitor)
        return false;

    if (pWindow->positionAnimation()->isBeingAnimated()) {
        if (PWINDOWWORKSPACE && PWINDOWWORKSPACE->type() != Workspace::eWorkspaceType::SPECIAL && PWINDOWWORKSPACE->m_renderOffset->isBeingAnimated())
            return false;
        // render window if window and monitor intersect
        // (when moving out of or through a monitor)
        CBox windowBox = pWindow->getFullWindowBoundingBox();
        if (PWINDOWWORKSPACE && PWINDOWWORKSPACE->m_renderOffset->isBeingAnimated())
            windowBox.translate(PWINDOWWORKSPACE->m_renderOffset->value());
        windowBox.translate(pWindow->presentation().floatingOffset());

        const CBox monitorBox = {pMonitor->m_position, pMonitor->m_size};
        if (!windowBox.intersection(monitorBox).empty() && (PWINDOWWORKSPACE == pMonitor->m_activeWorkspace || pWindow->presentation().movingFromMonitor()))
            return true;
    }

    return false;
}

bool IHyprRenderer::shouldRenderWindow(PHLWINDOW pWindow) {

    if (!validMapped(pWindow))
        return false;

    const auto PWORKSPACE = pWindow->presentation().workspace();

    if (!PWORKSPACE)
        return false;

    if ((pWindow->m_state & WINDOW_STATE_PINNED) || PWORKSPACE->m_forceRendering)
        return true;

    if (PWORKSPACE && PWORKSPACE->visible())
        return true;

    for (auto const& m : State::monitorState()->monitors()) {
        if (PWORKSPACE && PWORKSPACE->m_monitor == m && (PWORKSPACE->m_renderOffset->isBeingAnimated() || PWORKSPACE->m_alpha->isBeingAnimated()))
            return true;

        if (m->m_activeSpecialWorkspace == PWORKSPACE)
            return true;
    }

    return false;
}

bool IHyprRenderer::shouldRenderMonitor(PHLMONITOR monitor) {
    static auto PDAMAGETRACKINGMODE = CConfigValue<Config::INTEGER>("debug:damage_tracking");
    bool        hasChanged          = monitor->m_output->needsFrame || monitor->m_damage.hasChanged() || monitor->m_overlayDamage.hasChanged();

    if (!hasChanged && *PDAMAGETRACKINGMODE != DAMAGE_TRACKING_NONE && monitor->m_forceFullFrames == 0)
        return false;

    return true;
}

/**
* isSolitary = true when checked from isSolitaryBlocked
 */
bool IHyprRenderer::shouldUseOverlay(PHLMONITOR pMonitor, PHLWORKSPACE pWorkspace, bool isSolitary) {
    static auto POVER = CConfigValue<Config::INTEGER>("render:use_overlay_plane");
    if (!*POVER || Screenshare::mgr()->isOutputBeingSSd(pMonitor))
        return false;

    if (*POVER == 1)
        return true;

    if (!isSolitary && pMonitor->m_solitaryClient.expired())
        return false;

    if (*POVER == 3) {
        const auto FS_WINDOW = Fullscreen::controller()->getFullscreenWindow(pWorkspace);
        return FS_WINDOW && FS_WINDOW->getContentType() == CONTENT_TYPE_GAME;
    }

    return true;
}

bool IHyprRenderer::shouldRenderWindowInScene(PHLWINDOW window, PHLMONITOR monitor, PHLWORKSPACE workspace, eSceneMode mode) {
    if (mode == eSceneMode::MONITOR)
        return sceneSelectsWindow(mode, {.monitorVisible = shouldRenderWindow(window, monitor)});

    return sceneSelectsWindow(mode,
                              {
                                  .mapped             = window->mapped(),
                                  .hidden             = window->isHidden(),
                                  .belongsToWorkspace = workspace && window->presentation().workspace() == workspace,
                                  .floating           = window->isFloating(),
                                  .pinned             = sc<bool>(window->m_state & WINDOW_STATE_PINNED),
                                  .onOwnerMonitor     = window->presentation().monitor() == monitor,
                              });
}

void IHyprRenderer::renderWorkspaceWindowsFullscreen(CRenderContext& ctx, PHLMONITOR pMonitor, PHLWORKSPACE pWorkspace, const Time::steady_tp& time) {
    renderWorkspaceWindowsFullscreen(ctx, pMonitor, pWorkspace, time, eSceneMode::MONITOR);
}

void IHyprRenderer::renderWorkspaceWindowsFullscreen(CRenderContext& ctx, PHLMONITOR pMonitor, PHLWORKSPACE pWorkspace, const Time::steady_tp& time, eSceneMode mode) {
    PHLWINDOW  pWorkspaceWindow = nullptr;
    const bool SPECIAL          = pWorkspace->type() == Workspace::eWorkspaceType::SPECIAL;

    Event::bus()->m_events.render.stage.emit({RENDER_PRE_WINDOWS, pMonitor, ctx});

    // pre-filter renderable windows once for the tiled + floating passes
    std::vector<PHLWINDOW> windows;
    windows.reserve(Desktop::windowState()->windows().size());
    for (auto const& w : Desktop::windowState()->windows()) {
        if (!shouldRenderWindowInScene(w, pMonitor, pWorkspace, mode))
            continue;

        // Workspace scenes draw pinned windows exactly once, above fullscreen.
        if (mode != eSceneMode::MONITOR && w->isFloating() && (w->m_state & WINDOW_STATE_PINNED))
            continue;

        if (w->presentation().alphaValue(WINDOW_ALPHA_FADE) * w->presentation().alphaValue(WINDOW_ALPHA_FULLSCREEN) == 0.f)
            continue;

        if (Fullscreen::controller()->isPresentedFullscreen(w))
            continue;

        windows.emplace_back(w);
    }

    // tiled windows that are fading out
    for (auto const& w : windows) {
        if (w->isFloating())
            continue;

        if (SPECIAL != w->presentation().onSpecialWorkspace())
            continue;

        renderWindow(ctx, w, pMonitor, w->presentation().renderPresentation(mode), time, true, RENDER_PASS_ALL);
    }
    renderFadeouts(ctx, pMonitor, Desktop::FADEOUT_PLANE_WINDOW_TILED, pWorkspace, mode);

    // and floating ones too
    for (auto const& w : windows) {
        if (!w->isFloating())
            continue;

        if (w->presentation().monitor() == pWorkspace->m_monitor && SPECIAL != w->presentation().onSpecialWorkspace())
            continue;

        if (w->presentation().isFadingOutUnderFullscreen())
            continue; // render these over fullscreen so the fade-out is visible

        renderWindow(ctx, w, pMonitor, w->presentation().renderPresentation(mode), time, true, RENDER_PASS_ALL);
    }
    renderFadeouts(ctx, pMonitor, Desktop::FADEOUT_PLANE_WINDOW_FLOATING, pWorkspace, mode);

    // TODO: this pass sucks
    for (auto const& w : Desktop::windowState()->windows()) {
        if (mode != eSceneMode::MONITOR && w->isFloating() && (w->m_state & WINDOW_STATE_PINNED))
            continue;

        const auto PWORKSPACE = w->presentation().workspace();

        if (PWORKSPACE != pWorkspace || !Fullscreen::controller()->isPresentedFullscreen(w)) {
            if (mode != eSceneMode::MONITOR)
                continue;

            if (!(PWORKSPACE && (PWORKSPACE->m_renderOffset->isBeingAnimated() || PWORKSPACE->m_alpha->isBeingAnimated() || PWORKSPACE->m_forceRendering)))
                continue;

            if (w->presentation().monitor() != pMonitor)
                continue;
        }

        if (!Fullscreen::controller()->isPresentedFullscreen(w))
            continue;

        if (w->presentation().monitor() == pWorkspace->m_monitor && SPECIAL != w->presentation().onSpecialWorkspace())
            continue;

        if (shouldRenderWindowInScene(w, pMonitor, pWorkspace, mode))
            renderWindow(ctx, w, pMonitor, w->presentation().renderPresentation(mode), time,
                         Fullscreen::controller()->getPresentedFullscreenModes(pWorkspace).internal != Fullscreen::FSMODE_FULLSCREEN, RENDER_PASS_ALL);

        if (PWORKSPACE != pWorkspace)
            continue;

        pWorkspaceWindow = w;
    }

    if (!pWorkspaceWindow)
        return; // this will produce one blank frame. Oh well.

    // then render windows over fullscreen.
    for (auto const& w : Desktop::windowState()->windows()) {
        if (mode != eSceneMode::MONITOR && w->isFloating() && (w->m_state & WINDOW_STATE_PINNED))
            continue;

        const bool shouldSkipWindow = w->presentation().workspace() != pWorkspaceWindow->presentation().workspace() || !w->isFloating() ||
            !w->presentation().shouldRenderOverFullscreen() || !w->mapped() || Fullscreen::controller()->isPresentedFullscreen(w);

        if (shouldSkipWindow)
            continue;

        if (mode != eSceneMode::MONITOR && !shouldRenderWindowInScene(w, pMonitor, pWorkspace, mode))
            continue;

        const bool mismatchedSpecialWorkspace = w->presentation().monitor() == pWorkspace->m_monitor && SPECIAL != w->presentation().onSpecialWorkspace();

        if (mismatchedSpecialWorkspace)
            continue;

        renderWindow(ctx, w, pMonitor, w->presentation().renderPresentation(mode), time, true, RENDER_PASS_ALL);
    }
    renderFadeouts(ctx, pMonitor, Desktop::FADEOUT_PLANE_WINDOW_OVER_FULLSCREEN, pWorkspace, mode);
}

void IHyprRenderer::renderWorkspaceWindows(CRenderContext& ctx, PHLMONITOR pMonitor, PHLWORKSPACE pWorkspace, const Time::steady_tp& time) {
    renderWorkspaceWindows(ctx, pMonitor, pWorkspace, time, eSceneMode::MONITOR);
}

void IHyprRenderer::renderWorkspaceWindows(CRenderContext& ctx, PHLMONITOR pMonitor, PHLWORKSPACE pWorkspace, const Time::steady_tp& time, eSceneMode mode) {
    PHLWINDOW  lastWindow;
    const bool SPECIAL = pWorkspace->type() == Workspace::eWorkspaceType::SPECIAL;

    Event::bus()->m_events.render.stage.emit({RENDER_PRE_WINDOWS, pMonitor, ctx});

    std::vector<PHLWINDOWREF> windows;
    windows.reserve(Desktop::windowState()->windows().size());

    for (auto const& w : Desktop::windowState()->windows()) {
        const bool isNotRenderable = w->isHidden() || !w->mapped();

        if (isNotRenderable)
            continue;

        if (!shouldRenderWindowInScene(w, pMonitor, pWorkspace, mode))
            continue;

        windows.emplace_back(w);
    }

    // Non-floating main
    for (auto& w : windows) {
        if (w->isFloating())
            continue; // floating are in the second pass

        // some things may force us to ignore the special/not special disparity
        const auto PWORKSPACE           = w->presentation().workspace();
        const bool IGNORE_SPECIAL_CHECK = w->presentation().movingFromMonitor() && (PWORKSPACE && !PWORKSPACE->visible());

        if (!IGNORE_SPECIAL_CHECK && SPECIAL != w->presentation().onSpecialWorkspace())
            continue;

        // render active window after all others of this pass
        if (w == Desktop::focusState()->window()) {
            lastWindow = w.lock();
            continue;
        }

        // render the bad boy
        renderWindow(ctx, w.lock(), pMonitor, w->presentation().renderPresentation(mode), time, true, RENDER_PASS_MAIN);
        if (mode == eSceneMode::MONITOR)
            w.reset();
    }

    if (lastWindow)
        renderWindow(ctx, lastWindow, pMonitor, lastWindow->presentation().renderPresentation(mode), time, true, RENDER_PASS_MAIN);

    lastWindow.reset();

    renderFadeouts(ctx, pMonitor, Desktop::FADEOUT_PLANE_WINDOW_TILED, pWorkspace, mode);

    // Non-floating popup
    for (auto& w : windows) {
        if (!w)
            continue;

        if (w->isFloating())
            continue; // floating are in the second pass

        // some things may force us to ignore the special/not special disparity
        const auto PWORKSPACE           = w->presentation().workspace();
        const bool IGNORE_SPECIAL_CHECK = w->presentation().movingFromMonitor() && (PWORKSPACE && !PWORKSPACE->visible());

        if (!IGNORE_SPECIAL_CHECK && SPECIAL != w->presentation().onSpecialWorkspace())
            continue;

        // render the bad boy
        renderWindow(ctx, w.lock(), pMonitor, w->presentation().renderPresentation(mode), time, true, RENDER_PASS_POPUP);
        w.reset();
    }

    // floating on top
    for (auto& w : windows) {
        if (!w)
            continue;

        if (!w->isFloating() || (w->m_state & WINDOW_STATE_PINNED))
            continue;

        // some things may force us to ignore the special/not special disparity
        const auto PWORKSPACE           = w->presentation().workspace();
        const bool IGNORE_SPECIAL_CHECK = (w->presentation().movingFromMonitor() && (PWORKSPACE && !PWORKSPACE->visible()))
            // If the window is currently on a special workspace but is visible on this normal workspace, we should render it in this workspace as well
            || (!SPECIAL && PWORKSPACE->m_monitor != pMonitor && w->presentation().onSpecialWorkspace() && shouldRenderWindow(w.lock(), pMonitor));

        if (!IGNORE_SPECIAL_CHECK && SPECIAL != w->presentation().onSpecialWorkspace())
            continue;

        // render the bad boy
        renderWindow(ctx, w.lock(), pMonitor, w->presentation().renderPresentation(mode), time, true, RENDER_PASS_ALL);
    }
    renderFadeouts(ctx, pMonitor, Desktop::FADEOUT_PLANE_WINDOW_FLOATING, pWorkspace, mode);
}

bool IHyprRenderer::bindOffMain(CRenderContext& ctx) {
    const auto framebuffer = getWorkBuffer(ctx);
    if (!framebuffer)
        return false;
    bindFB(ctx, framebuffer);
    draw(ctx, CClearPassElement::SClearData{{0, 0, 0, 0}});
    return true;
}

void IHyprRenderer::bindBackOnMain(CRenderContext& ctx) {
    bindFB(ctx, ctx.m_data.mainFB);
}

// pushes a surface pass element for each surface in the tree
static void pushSurfaceTree(CRenderContext& ctx, SP<CWLSurfaceResource> root, CSurfacePassElement::SRenderData& renderdata, bool rootIsMain) {
    root->breadthfirst(
        [&ctx, &renderdata, &root, rootIsMain](SP<CWLSurfaceResource> s, const Vector2D& offset, void* data) {
            if (!s->m_current.texture)
                return;

            if (s->m_current.size.x < 1 || s->m_current.size.y < 1)
                return;

            renderdata.localPos    = offset;
            renderdata.texture     = s->m_current.texture;
            renderdata.surface     = s;
            renderdata.mainSurface = rootIsMain && s == root;
            IHyprRenderer::addPassElement(ctx, makeUnique<CSurfacePassElement>(renderdata));
            renderdata.surfaceCounter++;
        },
        nullptr);
}

void IHyprRenderer::addPassElement(CRenderContext& ctx, UP<IPassElement>&& element) {
    currentPass(ctx).add(std::move(element));
}

CRenderPass& IHyprRenderer::currentPass(CRenderContext& ctx) {
    return ctx.m_currentPass ? *ctx.m_currentPass : ctx.m_pass;
}

UP<CScopeGuard> IHyprRenderer::redirectPass(CRenderContext& ctx, CRenderPass* pass) {
    const auto oldPass = ctx.m_currentPass;
    ctx.m_currentPass  = pass;
    return makeUnique<CScopeGuard>([&ctx, oldPass] { ctx.m_currentPass = oldPass; });
}

static bool popupInputAllowsRendering(WP<Desktop::View::CPopup> popup) {
    if (!popup || !popup->resource())
        return false;

    const auto WINDOW = popup->windowOwner();
    if (!WINDOW)
        return popup->acceptsInput();

    if (popup->isInputBlocked() || !WINDOW->mapped() || !WINDOW->focusAvailable() || WINDOW->hasInputBlockedReasonsBesides(Desktop::View::FOCUS_BLOCK_BELOW_FULLSCREEN))
        return false;

    if (Fullscreen::controller()->getPresentedFullscreenWindow(WINDOW->presentation().workspace()) && !Fullscreen::controller()->isAllowedOverPresentedFullscreen(WINDOW))
        return false;

    return Render::renderer()->shouldRenderWindow(WINDOW);
}

static bool shouldRenderPopup(WP<Desktop::View::CPopup> popup, bool workspaceScene) {
    if (!popup || !popup->mapped() || !popup->resource())
        return false;

    return sceneSelectsPopup(workspaceScene,
                             {
                                 .mapped       = true,
                                 .hasResource  = true,
                                 .alphaVisible = popup->alphaNonZero(),
                                 .inert        = popup->inert(),
                                 .acceptsInput = !workspaceScene && popupInputAllowsRendering(popup),
                             });
}

void IHyprRenderer::renderWindow(CRenderContext& ctx, PHLWINDOW pWindow, PHLMONITOR pMonitor, const SWindowRenderPresentation& presentation, const Time::steady_tp& time,
                                 bool decorate, eRenderPassMode mode, bool ignorePosition, bool standalone) {
    if (!ctx.shouldRenderContent(pWindow->m_ruleApplicator->noScreenShare().valueOrDefault()))
        return;

    if (pWindow->isHidden() && !standalone)
        return;

    if (!standalone && !presentation.alphaVisible)
        return;

    if (!pWindow->mapped())
        return;

    TRACY_GPU_ZONE("RenderWindow");

    const auto                       WORKSPACEOFFSET = presentation.workspaceOffset;
    const auto                       FLOATINGOFFSET  = presentation.floatingOffset;
    const auto                       REALPOS         = pWindow->position(Desktop::View::IGeometric::GEOMETRIC_CURRENT) + WORKSPACEOFFSET;
    static auto                      PDIMAROUND      = CConfigValue<Config::FLOAT>("decoration:dim_around");

    CSurfacePassElement::SRenderData renderdata = {pMonitor, time};
    renderdata.workspacePresentation            = presentation;
    const auto REALSIZE                         = pWindow->size(Desktop::View::IGeometric::GEOMETRIC_CURRENT);
    CBox       textureBox                       = {REALPOS.x, REALPOS.y, std::max(REALSIZE.x, 5.0), std::max(REALSIZE.y, 5.0)};

    renderdata.pos.x = textureBox.x;
    renderdata.pos.y = textureBox.y;
    renderdata.w     = textureBox.w;
    renderdata.h     = textureBox.h;

    if (ignorePosition) {
        renderdata.pos.x = pMonitor->m_position.x;
        renderdata.pos.y = pMonitor->m_position.y;
    } else if (!ctx.readOnlyEffects()) {
        pWindow->presentation().setNotResponding(pWindow->isNotResponding());
    }

    if (standalone)
        decorate = false;

    renderdata.surface   = pWindow->wlSurface()->resource();
    renderdata.dontRound = Fullscreen::controller()->isPresentedFullscreen(pWindow, Fullscreen::FSMODE_FULLSCREEN);
    renderdata.fadeAlpha = presentation.fadeAlpha;
    renderdata.alpha     = presentation.alpha;
    renderdata.decorate  = decorate && !pWindow->backend().traits().suggestsNoBorder && !Fullscreen::controller()->isPresentedFullscreen(pWindow, Fullscreen::FSMODE_FULLSCREEN);
    renderdata.rounding  = standalone || renderdata.dontRound ? Math::SCornerRadii{} : pWindow->presentation().surfaceRounding() * pMonitor->m_scale;
    renderdata.roundingPower = standalone || renderdata.dontRound ? 2.0f : pWindow->presentation().roundingPower();
    renderdata.blur          = !standalone && !ctx.m_renderingSnapshot && pWindow->shouldBlur(presentation);
    renderdata.pWindow       = pWindow;

    if (standalone) {
        renderdata.alpha     = 1.f;
        renderdata.fadeAlpha = 1.f;
    }

    // apply opaque
    if (pWindow->m_ruleApplicator->opaque().valueOrDefault())
        renderdata.alpha = 1.f;

    renderdata.pWindow = pWindow;

    // for plugins
    ctx.m_data.currentWindow = pWindow;

    Event::bus()->m_events.render.stage.emit({RENDER_PRE_WINDOW, pMonitor, ctx});

    const auto fullAlpha = renderdata.alpha * renderdata.fadeAlpha;

    if (*PDIMAROUND && pWindow->m_ruleApplicator->dimAround().valueOrDefault() && !ctx.m_renderingSnapshot && mode != RENDER_PASS_POPUP) {
        CBox                        monbox = {0, 0, ctx.m_data.pMonitor->m_transformedSize.x, ctx.m_data.pMonitor->m_transformedSize.y};
        CRectPassElement::SRectData data;
        data.color = CHyprColor(0, 0, 0, *PDIMAROUND * fullAlpha);
        data.box   = monbox;
        addPassElement(ctx, makeUnique<CRectPassElement>(data));
    }

    renderdata.pos += FLOATINGOFFSET;

    // if window is floating and we have a slide animation, clip it to its full bb
    if (!ignorePosition && pWindow->isFloating() && !Fullscreen::controller()->isPresentedFullscreen(pWindow) && presentation.workspaceOffsetAnimating &&
        !(pWindow->m_state & WINDOW_STATE_PINNED)) {
        CRegion rg         = pWindow->getFullWindowBoundingBox().translate(-pMonitor->m_position + WORKSPACEOFFSET + FLOATINGOFFSET).scale(pMonitor->m_scale).round();
        renderdata.clipBox = rg.getExtents();
    }

    // render window decorations first, if not fullscreen full
    if (mode == RENDER_PASS_ALL || mode == RENDER_PASS_MAIN) {

        const bool      TRANSFORMEDWINDOW = pWindow->effects().hasActiveTransformers();
        UP<CRenderPass> transformedPass;
        UP<CScopeGuard> passRedirect;
        const bool      windowBlur         = renderdata.blur;
        const bool      windowBlurUsesLive = windowBlur && !shouldUseNewBlurOptimizations(ctx, nullptr, pWindow);
        const auto      backdropScope      = makeShared<SBackdropScope>();

        addPassElement(ctx, makeUnique<CBackdropScopePassElement>(CBackdropScopePassElement::eAction::BEGIN, backdropScope));

        if (TRANSFORMEDWINDOW) {
            transformedPass = makeUnique<CRenderPass>();
            passRedirect    = redirectPass(ctx, transformedPass.get());
            renderdata.blur = false;

            pWindow->effects().preWindowRender(ctx, &renderdata);
        }

        if (renderdata.decorate) {
            for (auto const& wd : pWindow->presentation().decorations()) {
                if (wd->getDecorationLayer() != DECORATION_LAYER_BOTTOM)
                    continue;

                wd->draw(ctx, pMonitor, fullAlpha, presentation);
            }

            for (auto const& wd : pWindow->presentation().decorations()) {
                if (wd->getDecorationLayer() != DECORATION_LAYER_UNDER)
                    continue;

                wd->draw(ctx, pMonitor, fullAlpha, presentation);
            }
        }

        static auto PXWLUSENN = CConfigValue<Config::BOOL>("xwayland:use_nearest_neighbor");
        if ((pWindow->backend().isX11() && *PXWLUSENN) || pWindow->m_ruleApplicator->nearestNeighbor().valueOrDefault())
            renderdata.useNearestNeighbor = true;

        if (!TRANSFORMEDWINDOW && pWindow->wlSurface()->small() && !pWindow->wlSurface()->m_fillIgnoreSmall && renderdata.blur) {
            CBox wb = {renderdata.pos.x - pMonitor->m_position.x, renderdata.pos.y - pMonitor->m_position.y, renderdata.w, renderdata.h};
            wb.scale(pMonitor->m_scale).round();
            CRectPassElement::SRectData data;
            data.color                 = CHyprColor(0, 0, 0, 0);
            data.box                   = wb;
            data.round                 = renderdata.dontRound ? Math::SCornerRadii{} : renderdata.rounding.inset(1.F);
            data.blur                  = true;
            data.blurA                 = renderdata.fadeAlpha;
            data.xray                  = shouldUseNewBlurOptimizations(ctx, nullptr, pWindow);
            data.blurPatternBox        = wb;
            data.blurOwner             = pWindow;
            data.workspacePresentation = presentation;
            addPassElement(ctx, makeUnique<CRectPassElement>(data));
            renderdata.blur = false;
        }

        renderdata.surfaceCounter = 0;
        pushSurfaceTree(ctx, pWindow->wlSurface()->resource(), renderdata, true);

        renderdata.useNearestNeighbor = false;

        if (renderdata.decorate) {
            for (auto const& wd : pWindow->presentation().decorations()) {
                if (wd->getDecorationLayer() != DECORATION_LAYER_OVER)
                    continue;

                wd->draw(ctx, pMonitor, fullAlpha, presentation);
            }
        }

        if (TRANSFORMEDWINDOW) {
            passRedirect.reset();

            CBox currentBox = pWindow->getFullWindowBoundingBox();
            currentBox.translate(WORKSPACEOFFSET + FLOATINGOFFSET - pMonitor->m_position);
            CBox            transformedBox = pWindow->effects().transformedExtents(currentBox);

            SMotionBlurData windowMotionBlur;
            if (!standalone && !ctx.m_renderingSnapshot) {
                pWindow->effects().amendTransformedRenderData(ctx, transformedBox, &windowMotionBlur, presentation);
            }

            CBox blurBox = {renderdata.pos.x - pMonitor->m_position.x, renderdata.pos.y - pMonitor->m_position.y, renderdata.w, renderdata.h};
            blurBox.scale(pMonitor->m_scale).round();

            addPassElement(ctx,
                           makeUnique<CTransformedWindowPassElement>(CTransformedWindowPassElement::SData{
                               .pass                  = std::move(transformedPass),
                               .window                = pWindow,
                               .currentBox            = currentBox,
                               .blurBox               = blurBox,
                               .blur                  = windowBlur,
                               .blurUsesLive          = windowBlurUsesLive,
                               .blurA                 = renderdata.fadeAlpha,
                               .blurRound             = renderdata.dontRound ? Math::SCornerRadii{} : renderdata.rounding.inset(1.F),
                               .blurRoundingPower     = renderdata.roundingPower,
                               .transformedBox        = transformedBox,
                               .motionBlur            = windowMotionBlur,
                               .standalone            = standalone,
                               .renderingSnapshot     = ctx.m_renderingSnapshot,
                               .workspacePresentation = presentation,
                           }));

            renderdata.blur = windowBlur;
        }

        addPassElement(ctx, makeUnique<CBackdropScopePassElement>(CBackdropScopePassElement::eAction::END, backdropScope));
    }

    ctx.m_data.clipBox = CBox();

    if (mode == RENDER_PASS_ALL || mode == RENDER_PASS_POPUP) {
        if (!pWindow->backend().isX11()) {
            const auto GEOM = pWindow->backend().geometry().box;

            renderdata.pos -= GEOM.pos();
            renderdata.dontRound       = true; // don't round popups
            renderdata.pMonitor        = pMonitor;
            renderdata.squishOversized = false; // don't squish popups
            renderdata.popup           = true;

            static CConfigValue PBLURIGNOREA = CConfigValue<Config::FLOAT>("decoration:blur:popups_ignorealpha");

            renderdata.blur = !ctx.m_renderingSnapshot && pWindow->popupHead()->shouldBlur();

            if (renderdata.blur) {
                renderdata.discardMode |= DISCARD_ALPHA;
                renderdata.discardOpacity = *PBLURIGNOREA;
            }

            if (pWindow->m_ruleApplicator->nearestNeighbor().valueOrDefault())
                renderdata.useNearestNeighbor = true;

            renderdata.surfaceCounter  = 0;
            const auto PARENTFADEALPHA = renderdata.fadeAlpha;

            pWindow->popupHead()->breadthfirst(
                [&ctx, &renderdata, PARENTFADEALPHA](WP<Desktop::View::CPopup> popup, void* data) {
                    if (!shouldRenderPopup(popup, renderdata.workspacePresentation.workspaceScene))
                        return;

                    const auto     pos    = popup->coordsRelativeToParent();
                    const Vector2D oldPos = renderdata.pos;
                    renderdata.pos += pos;
                    renderdata.fadeAlpha = PARENTFADEALPHA * popup->alpha()[POPUP_ALPHA_FADE]->value();

                    pushSurfaceTree(ctx, popup->wlSurface()->resource(), renderdata, false);

                    renderdata.pos = oldPos;
                },
                &renderdata);

            renderdata.fadeAlpha = PARENTFADEALPHA;
            renderdata.alpha     = 1.F;
        }

        if (decorate) {
            for (auto const& wd : pWindow->presentation().decorations()) {
                if (wd->getDecorationLayer() != DECORATION_LAYER_OVERLAY)
                    continue;

                wd->draw(ctx, pMonitor, fullAlpha, presentation);
            }
        }
    }

    Event::bus()->m_events.render.stage.emit({RENDER_POST_WINDOW, pMonitor, ctx});

    ctx.m_data.currentWindow.reset();
}

void IHyprRenderer::draw(CRenderContext& ctx, WP<IPassElement> element, const CRegion& damage) {
    ASSERT(element);
    if (!element)
        return;

    elementRenderer()->drawElement(ctx, element, damage);
}

void IHyprRenderer::draw(CRenderContext& ctx, const CBorderPassElement::SBorderData& data, const CRegion& damage) {
    elementRenderer()->drawElement(ctx, makeUnique<CBorderPassElement>(data), damage);
}

void IHyprRenderer::draw(CRenderContext& ctx, const CClearPassElement::SClearData& data, const CRegion& damage) {
    elementRenderer()->drawElement(ctx, makeUnique<CClearPassElement>(data), damage);
}

void IHyprRenderer::draw(CRenderContext& ctx, const CFramebufferElement::SFramebufferElementData& data, const CRegion& damage) {
    elementRenderer()->drawElement(ctx, makeUnique<CFramebufferElement>(data), damage);
}

void IHyprRenderer::draw(CRenderContext& ctx, const CRectPassElement::SRectData& data, const CRegion& damage) {
    elementRenderer()->drawElement(ctx, makeUnique<CRectPassElement>(data), damage);
}

void IHyprRenderer::draw(CRenderContext& ctx, const CRendererHintsPassElement::SData& data, const CRegion& damage) {
    elementRenderer()->drawElement(ctx, makeUnique<CRendererHintsPassElement>(data), damage);
}

void IHyprRenderer::draw(CRenderContext& ctx, const CShadowPassElement::SShadowData& data, const CRegion& damage) {
    elementRenderer()->drawElement(ctx, makeUnique<CShadowPassElement>(data), damage);
}

void IHyprRenderer::draw(CRenderContext& ctx, const CSurfacePassElement::SRenderData& data, const CRegion& damage) {
    elementRenderer()->drawElement(ctx, makeUnique<CSurfacePassElement>(data), damage);
}

void IHyprRenderer::draw(CRenderContext& ctx, const CTexPassElement::SRenderData& data, const CRegion& damage) {
    elementRenderer()->drawElement(ctx, makeUnique<CTexPassElement>(data), damage);
}

void IHyprRenderer::draw(CRenderContext& ctx, const CTextureMatteElement::STextureMatteData& data, const CRegion& damage) {
    elementRenderer()->drawElement(ctx, makeUnique<CTextureMatteElement>(data), damage);
}

void IHyprRenderer::bindFB(CRenderContext& ctx, SP<IFramebuffer> fb) {
    fb->bind();
    ctx.m_data.currentFB = fb;
}

CTempFramebufferScope IHyprRenderer::bindTempFB(CRenderContext& ctx, SP<IFramebuffer> fb) {
    return CTempFramebufferScope{*this, ctx, std::move(fb)};
}

CTempFramebufferScope::CTempFramebufferScope(IHyprRenderer& renderer, CRenderContext& ctx, SP<IFramebuffer> fb) :
    m_renderer(renderer), m_ctx(ctx), m_oldFB(ctx.m_data.currentFB), m_hasBackend(!!renderer.glBackend()), m_bindings(renderer.glBackend()) {
    m_renderer.bindFB(m_ctx, std::move(fb));
}

CTempFramebufferScope::~CTempFramebufferScope() {
    m_ctx.m_data.currentFB = std::move(m_oldFB);
    if (!m_hasBackend && m_ctx.m_data.currentFB)
        m_renderer.bindFB(m_ctx, m_ctx.m_data.currentFB);
}

bool IHyprRenderer::preBlurQueued(PHLMONITORREF pMonitor) {
    static auto PBLURNEWOPTIMIZE = CConfigValue<Config::BOOL>("decoration:blur:new_optimizations");
    static auto PBLUR            = CConfigValue<Config::BOOL>("decoration:blur:enabled");

    if (!pMonitor)
        return false;
    return pMonitor->m_blurFBDirty && *PBLURNEWOPTIMIZE && *PBLUR && pMonitor->m_blurFBShouldRender;
}

bool IHyprRenderer::preBlurQueued(CRenderContext& ctx) {
    if (!ctx.readOnlyEffects())
        return preBlurQueued(ctx.m_data.pMonitor);

    static auto PBLUR     = CConfigValue<Config::BOOL>("decoration:blur:enabled");
    const auto& resources = ctx.sceneResources();
    // Insert a conditional marker before windows. Pass analysis determines demand.
    return *PBLUR && resources->blurDirty() && resources->canPrecomputeBlur();
}

SP<ITexture> IHyprRenderer::createTexture(const SP<Aquamarine::IBuffer> buffer, bool keepDataCopy) {
    if (!buffer)
        return createTexture();

    auto attrs = buffer->dmabuf();

    if (!attrs.success) {
        // attempt shm
        auto shm = buffer->shm();

        if (!shm.success) {
            LOG(Log::ERR, "Cannot create a texture: buffer has no dmabuf or shm");
            return createTexture(buffer->opaque);
        }

        auto [pixelData, fmt, bufLen] = buffer->beginDataPtr(0);

        return createTexture(fmt, pixelData, bufLen, shm.size, keepDataCopy, buffer->opaque);
    }

    auto tex = createTexture(attrs, buffer->opaque);

    if (!tex) {
        LOG(Log::ERR, "Cannot create a texture: failed to create an Image");
        return createTexture(buffer->opaque);
    }

    return tex;
}

void IHyprRenderer::renderLayer(CRenderContext& ctx, PHLLS pLayer, PHLMONITOR pMonitor, const Time::steady_tp& time, bool popups, bool lockscreen, bool workspaceScene) {
    if (!pLayer)
        return;

    if (!ctx.shouldRenderContent(pLayer->m_ruleApplicator->noScreenShare().valueOrDefault()))
        return;

    if (!pLayer->mapped() || (!workspaceScene && !pLayer->acceptsInput()) || !pLayer->alphaNonZero())
        return;

    // skip rendering based on abovelock rule and make sure to not render abovelock layers twice
    if ((pLayer->m_ruleApplicator->aboveLock().valueOrDefault() && !lockscreen && SessionLock::mgr()->isSessionLocked()) ||
        (lockscreen && !pLayer->m_ruleApplicator->aboveLock().valueOrDefault()))
        return;

    static auto PDIMAROUND = CConfigValue<Config::FLOAT>("decoration:dim_around");

    if (*PDIMAROUND && pLayer->m_ruleApplicator->dimAround().valueOrDefault() && !ctx.m_renderingSnapshot && !popups) {
        CRectPassElement::SRectData data;
        data.box   = {0, 0, pMonitor->m_transformedSize.x, pMonitor->m_transformedSize.y};
        data.color = CHyprColor(0, 0, 0, *PDIMAROUND * pLayer->alpha()[LS_ALPHA_FADE]->value());
        addPassElement(ctx, makeUnique<CRectPassElement>(data));
    }

    TRACY_GPU_ZONE("RenderLayer");

    const auto                       REALPOS = pLayer->position(Desktop::View::IGeometric::GEOMETRIC_CURRENT);
    const auto                       REALSIZ = pLayer->size(Desktop::View::IGeometric::GEOMETRIC_CURRENT);

    CSurfacePassElement::SRenderData renderdata = {pMonitor, time, REALPOS};
    renderdata.fadeAlpha                        = pLayer->alpha()[LS_ALPHA_FADE]->value();
    renderdata.blur                             = !ctx.m_renderingSnapshot && pLayer->shouldBlur();
    renderdata.surface                          = pLayer->wlSurface()->resource();
    renderdata.decorate                         = false;
    renderdata.w                                = REALSIZ.x;
    renderdata.h                                = REALSIZ.y;
    renderdata.pLS                              = pLayer;
    renderdata.blockBlurOptimization            = pLayer->m_layer == ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM || pLayer->m_layer == ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND;

    renderdata.clipBox = CBox{0, 0, pMonitor->m_size.x, pMonitor->m_size.y}.scale(pMonitor->m_scale).round();
    if (renderdata.blur && pLayer->m_ruleApplicator->ignoreAlpha().hasValue()) {
        renderdata.discardMode |= DISCARD_ALPHA;
        renderdata.discardOpacity = pLayer->m_ruleApplicator->ignoreAlpha().valueOrDefault();
    }

    if (!popups)
        pushSurfaceTree(ctx, pLayer->wlSurface()->resource(), renderdata, true);

    renderdata.squishOversized = false; // don't squish popups
    renderdata.dontRound       = true;
    renderdata.popup           = true;
    renderdata.blur            = pLayer->m_ruleApplicator->blurPopups().valueOrDefault();
    renderdata.discardMode &= ~DISCARD_ALPHA;
    renderdata.discardOpacity = 0.F;
    if (renderdata.blur && pLayer->m_ruleApplicator->ignoreAlpha().hasValue()) {
        renderdata.discardMode |= DISCARD_ALPHA;
        renderdata.discardOpacity = pLayer->m_ruleApplicator->ignoreAlpha().valueOrDefault();
    }
    renderdata.surfaceCounter = 0;
    if (popups) {
        pLayer->popupHead()->breadthfirst(
            [&ctx, &renderdata, workspaceScene](WP<Desktop::View::CPopup> popup, void* data) {
                if (!shouldRenderPopup(popup, workspaceScene))
                    return;

                const auto SURF = popup->wlSurface()->resource();

                if (!SURF->m_current.texture)
                    return;

                if (SURF->m_current.size.x < 1 || SURF->m_current.size.y < 1)
                    return;

                Vector2D pos           = popup->coordsRelativeToParent();
                renderdata.localPos    = pos;
                renderdata.texture     = SURF->m_current.texture;
                renderdata.surface     = SURF;
                renderdata.mainSurface = false;
                addPassElement(ctx, makeUnique<CSurfacePassElement>(renderdata));
                renderdata.surfaceCounter++;
            },
            &renderdata);
    }
}

void IHyprRenderer::renderIMEPopup(CRenderContext& ctx, CInputPopup* pPopup, PHLMONITOR pMonitor, const Time::steady_tp& time) {
    const auto                       POS = pPopup->globalBox().pos();

    CSurfacePassElement::SRenderData renderdata = {pMonitor, time, POS};

    const auto                       SURF = pPopup->getSurface();

    renderdata.surface  = SURF;
    renderdata.decorate = false;
    renderdata.w        = SURF->m_current.size.x;
    renderdata.h        = SURF->m_current.size.y;

    static auto PBLUR        = CConfigValue<Config::BOOL>("decoration:blur:enabled");
    static auto PBLURIMES    = CConfigValue<Config::BOOL>("decoration:blur:input_methods");
    static auto PBLURIGNOREA = CConfigValue<Config::FLOAT>("decoration:blur:input_methods_ignorealpha");

    renderdata.blur = *PBLURIMES && *PBLUR;
    if (renderdata.blur) {
        renderdata.discardMode |= DISCARD_ALPHA;
        renderdata.discardOpacity = *PBLURIGNOREA;
    }

    pushSurfaceTree(ctx, SURF, renderdata, true);
}

void IHyprRenderer::renderSessionLockSurface(CRenderContext& ctx, WP<SessionLock::SSessionLockSurface> pSurface, PHLMONITOR pMonitor, const Time::steady_tp& time) {
    static auto                      PSESSIONLOCKXRAY = CConfigValue<Config::BOOL>("misc:session_lock_xray");
    static auto                      PSESSIONLOCKBLUR = CConfigValue<Config::BOOL>("misc:session_lock_blur");

    CSurfacePassElement::SRenderData renderdata = {pMonitor, time, pMonitor->m_position, pMonitor->m_position};

    renderdata.blur     = *PSESSIONLOCKBLUR && *PSESSIONLOCKXRAY;
    renderdata.surface  = pSurface->surface->surface();
    renderdata.decorate = false;
    renderdata.w        = pMonitor->m_size.x;
    renderdata.h        = pMonitor->m_size.y;

    pushSurfaceTree(ctx, renderdata.surface, renderdata, true);
}

void IHyprRenderer::renderMonitorBackground(CRenderContext& ctx, PHLMONITOR pMonitor, const Time::steady_tp& time, PHLWORKSPACE workspace, eSceneMode mode) {
    renderBackground(ctx, pMonitor);

    for (auto const& ls : pMonitor->m_layerSurfaceLayers[ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND]) {
        renderLayer(ctx, ls.lock(), pMonitor, time, false, false, mode != eSceneMode::MONITOR);
    }
    renderFadeouts(ctx, pMonitor, Desktop::FADEOUT_PLANE_LAYER_BACKGROUND, workspace, mode);
}

void IHyprRenderer::renderAllClientsForWorkspace(CRenderContext& ctx, PHLMONITOR pMonitor, PHLWORKSPACE pWorkspace, const Time::steady_tp& time, const Vector2D& translate,
                                                 const float& scale, eRenderLayers layers) {
    renderAllClientsForWorkspace(ctx, pMonitor, pWorkspace, time, eSceneMode::MONITOR, translate, scale, layers);
}

void IHyprRenderer::renderAllClientsForWorkspace(CRenderContext& ctx, PHLMONITOR pMonitor, PHLWORKSPACE pWorkspace, const Time::steady_tp& time, eSceneMode mode,
                                                 const Vector2D& translate, const float& scale, eRenderLayers layers) {
    static auto PXPMODE          = CConfigValue<Config::BOOL>("render:xp_mode");
    static auto PSESSIONLOCKXRAY = CConfigValue<Config::BOOL>("misc:session_lock_xray");

    if UNLIKELY (!pMonitor)
        return;

    if (mode != eSceneMode::MONITOR && !pWorkspace)
        return;

    if UNLIKELY (SessionLock::mgr()->isSessionLocked() && !*PSESSIONLOCKXRAY) {
        // We stop to render workspaces as soon as the lockscreen was sent the "locked" event.
        // In addition we make sure to stop rendering workspaces after misc:lockdead_screen_delay has passed.
        if (SessionLock::mgr()->shallConsiderLockMissing() || SessionLock::mgr()->clientLocked())
            return;
    }

    SRenderModifData RENDERMODIFDATA;
    if (translate != Vector2D{0, 0})
        RENDERMODIFDATA.modifs.emplace_back(SRenderModifData::eRenderModifType::RMOD_TYPE_TRANSLATE, translate);
    if UNLIKELY (scale != 1.f)
        RENDERMODIFDATA.modifs.emplace_back(SRenderModifData::eRenderModifType::RMOD_TYPE_SCALE, scale);

    auto& pass = currentPass(ctx);
    if UNLIKELY (!RENDERMODIFDATA.modifs.empty())
        pass.add(makeUnique<CRendererHintsPassElement>(CRendererHintsPassElement::SData{RENDERMODIFDATA}));

    CScopeGuard x([&pass, &RENDERMODIFDATA] {
        if (!RENDERMODIFDATA.modifs.empty())
            pass.add(makeUnique<CRendererHintsPassElement>(CRendererHintsPassElement::SData{SRenderModifData{}}));
    });

    if UNLIKELY (!pWorkspace) {
        // allow rendering without a workspace. In this case, just render layers.

        renderMonitorBackground(ctx, pMonitor, time, nullptr, mode);

        Event::bus()->m_events.render.stage.emit({RENDER_POST_WALLPAPER, pMonitor, ctx});

        for (auto const& ls : pMonitor->m_layerSurfaceLayers[ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM]) {
            renderLayer(ctx, ls.lock(), pMonitor, time);
        }
        renderFadeouts(ctx, pMonitor, Desktop::FADEOUT_PLANE_LAYER_BOTTOM);

        for (auto const& ls : pMonitor->m_layerSurfaceLayers[ZWLR_LAYER_SHELL_V1_LAYER_TOP]) {
            renderLayer(ctx, ls.lock(), pMonitor, time);
        }
        renderFadeouts(ctx, pMonitor, Desktop::FADEOUT_PLANE_LAYER_TOP);

        for (auto const& ls : pMonitor->m_layerSurfaceLayers[ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY]) {
            renderLayer(ctx, ls.lock(), pMonitor, time);
        }
        renderFadeouts(ctx, pMonitor, Desktop::FADEOUT_PLANE_LAYER_OVERLAY);

        return;
    }

    const auto SHELL_WORKSPACE = mode == eSceneMode::MONITOR ? nullptr : pWorkspace;
    if (layers & RL_BOTTOM) {
        if LIKELY (sceneIncludesShell(mode) && !*PXPMODE) {
            renderMonitorBackground(ctx, pMonitor, time, SHELL_WORKSPACE, mode);

            Event::bus()->m_events.render.stage.emit({RENDER_POST_WALLPAPER, pMonitor, ctx});

            for (auto const& ls : pMonitor->m_layerSurfaceLayers[ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM]) {
                renderLayer(ctx, ls.lock(), pMonitor, time, false, false, mode != eSceneMode::MONITOR);
            }
            renderFadeouts(ctx, pMonitor, Desktop::FADEOUT_PLANE_LAYER_BOTTOM, SHELL_WORKSPACE, mode);
        }

        // pre window pass
        if (preBlurQueued(ctx))
            addPassElement(ctx, makeUnique<CPreBlurElement>());
    }

    if (layers & RL_NORMAL) {
        if UNLIKELY /* subjective? */ (Fullscreen::controller()->getPresentedFullscreenWindow(pWorkspace))
            renderWorkspaceWindowsFullscreen(ctx, pMonitor, pWorkspace, time, mode);
        else
            renderWorkspaceWindows(ctx, pMonitor, pWorkspace, time, mode);
    }

    if (layers & RL_TOP) {
        // and then special
        if UNLIKELY (mode == eSceneMode::MONITOR && pMonitor->m_specialDim->value() != 0.F) {
            CRectPassElement::SRectData data;
            data.box   = {translate.x, translate.y, pMonitor->m_transformedSize.x * scale, pMonitor->m_transformedSize.y * scale};
            data.color = CHyprColor(0, 0, 0, pMonitor->m_specialDim->value());

            addPassElement(ctx, makeUnique<CRectPassElement>(data));
        }

        if UNLIKELY (mode == eSceneMode::MONITOR && pMonitor->m_specialBlur->value() != 0.F) {
            CRectPassElement::SRectData data;
            data.box   = {translate.x, translate.y, pMonitor->m_transformedSize.x * scale, pMonitor->m_transformedSize.y * scale};
            data.color = CHyprColor(0, 0, 0, 0);
            data.blur  = true;
            data.blurA = pMonitor->m_specialBlur->value();

            addPassElement(ctx, makeUnique<CRectPassElement>(data));
        }

        // special
        if (mode == eSceneMode::MONITOR) {
            for (auto const& ws : State::Workspace::state()->workspaces()) {
                if (!ws || ws->m_alpha->value() <= 0.F || ws->type() != Workspace::eWorkspaceType::SPECIAL || ws->m_monitor != pMonitor)
                    continue;

                if (Fullscreen::controller()->getPresentedFullscreenWindow(ws.lock()))
                    renderWorkspaceWindowsFullscreen(ctx, pMonitor, ws.lock(), time, mode);
                else
                    renderWorkspaceWindows(ctx, pMonitor, ws.lock(), time, mode);
            }
        }

        // pinned always above
        for (auto const& w : Desktop::windowState()->windows()) {
            if (w->isHidden() && !w->mapped())
                continue;

            if (!(w->m_state & WINDOW_STATE_PINNED) || !w->isFloating())
                continue;

            if (!shouldRenderWindowInScene(w, pMonitor, pWorkspace, mode))
                continue;

            // render the bad boy
            renderWindow(ctx, w, pMonitor, w->presentation().renderPresentation(mode), time, true, RENDER_PASS_ALL);
        }

        if (mode != eSceneMode::MONITOR)
            renderFadeouts(ctx, pMonitor, Desktop::FADEOUT_PLANE_WINDOW_PINNED, pWorkspace, mode);

        Event::bus()->m_events.render.stage.emit({RENDER_POST_WINDOWS, pMonitor, ctx});

        if (!sceneIncludesShell(mode)) {
            renderFadeouts(ctx, pMonitor, Desktop::FADEOUT_PLANE_POPUP, pWorkspace, mode);
            return;
        }

        // Render surfaces above windows for monitor
        for (auto const& ls : pMonitor->m_layerSurfaceLayers[ZWLR_LAYER_SHELL_V1_LAYER_TOP]) {
            renderLayer(ctx, ls.lock(), pMonitor, time, false, false, mode != eSceneMode::MONITOR);
        }
        renderFadeouts(ctx, pMonitor, Desktop::FADEOUT_PLANE_LAYER_TOP, SHELL_WORKSPACE, mode);

        for (auto const& ls : pMonitor->m_layerSurfaceLayers[ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY]) {
            renderLayer(ctx, ls.lock(), pMonitor, time, false, false, mode != eSceneMode::MONITOR);
        }
        renderFadeouts(ctx, pMonitor, Desktop::FADEOUT_PLANE_LAYER_OVERLAY, SHELL_WORKSPACE, mode);

        for (auto const& lsl : pMonitor->m_layerSurfaceLayers) {
            for (auto const& ls : lsl) {
                renderLayer(ctx, ls.lock(), pMonitor, time, true, false, mode != eSceneMode::MONITOR);
            }
        }
        renderFadeouts(ctx, pMonitor, Desktop::FADEOUT_PLANE_POPUP, SHELL_WORKSPACE, mode);

        if (mode == eSceneMode::MONITOR)
            renderDragIcon(ctx, pMonitor, time);
    }
}

void IHyprRenderer::renderIME(CRenderContext& ctx, PHLMONITOR pMonitor, const Time::steady_tp& now, const CBox& geometry) {
    Vector2D translate = {geometry.x, geometry.y};
    float    scale     = sc<float>(geometry.width) / pMonitor->m_transformedSize.x;

    TRACY_GPU_ZONE("RenderIME");

    if (!DELTALESSTHAN(sc<double>(geometry.width) / sc<double>(geometry.height), pMonitor->m_transformedSize.x / pMonitor->m_transformedSize.y, 0.01)) {
        LOG(Log::ERR, "Ignoring geometry in renderIME: aspect ratio mismatch");
        scale     = 1.f;
        translate = Vector2D{};
    }

    SRenderModifData RENDERMODIFDATA;
    if (translate != Vector2D{0, 0})
        RENDERMODIFDATA.modifs.emplace_back(SRenderModifData::eRenderModifType::RMOD_TYPE_TRANSLATE, translate);
    if UNLIKELY (scale != 1.f)
        RENDERMODIFDATA.modifs.emplace_back(SRenderModifData::eRenderModifType::RMOD_TYPE_SCALE, scale);

    auto& pass = currentPass(ctx);
    if UNLIKELY (!RENDERMODIFDATA.modifs.empty())
        pass.add(makeUnique<CRendererHintsPassElement>(CRendererHintsPassElement::SData{RENDERMODIFDATA}));

    CScopeGuard x([&pass, &RENDERMODIFDATA] {
        if (!RENDERMODIFDATA.modifs.empty())
            pass.add(makeUnique<CRendererHintsPassElement>(CRendererHintsPassElement::SData{SRenderModifData{}}));
    });

    // Render IME popups above everything
    for (auto const& imep : Input::mgr()->m_relay.m_inputMethodPopups) {
        if (imep->shouldBeRendered())
            renderIMEPopup(ctx, imep.get(), pMonitor, now);
    }
}

SP<ITexture> IHyprRenderer::getBackground(CRenderContext& ctx, PHLMONITOR pMonitor) {

    if (m_backgroundResourceFailed)
        return nullptr;

    if (!m_backgroundResource) {
        // queue the asset to be created
        requestBackgroundResource();
        return nullptr;
    }

    if (!m_backgroundResource->m_ready)
        return nullptr;

    LOG(Log::DEBUG, "Creating a texture for BGTex");
    SP<ITexture> backgroundTexture = createTexture(m_backgroundResource->m_asset.cairoSurface->cairo());

    if (!backgroundTexture || !backgroundTexture->ok())
        return nullptr;

    LOG(Log::DEBUG, "BGTex created for monitor {}", pMonitor->m_name);

    const int monW  = (int)std::round(pMonitor->m_transformedSize.x);
    const int monH  = (int)std::round(pMonitor->m_transformedSize.y);
    const int origW = backgroundTexture->m_size.x;
    const int origH = backgroundTexture->m_size.y;

    if (monW > 0 && monH > 0) {
        const double scaleX = (double)monW / origW;
        const double scaleY = (double)monH / origH;
        const double scale  = std::max(scaleX, scaleY);

        // scale the background if it's larger than the monitor
        if (scale < 1.0) {
            auto fb = createFB("BGTex scale");
            fb->alloc(monW, monH);

            GL::CFramebufferBindingGuard bindings{glBackend()};
            auto                         state = ctx.saveDrawState();
            bindFB(ctx, fb);

            ctx.m_data.fbSize = Vector2D{monW, monH};
            setProjectionType(ctx, RPT_EXPORT);
            ctx.m_data.transformDamage = false;
            setViewport(0, 0, monW, monH);

            draw(ctx, CClearPassElement::SClearData{{0.F, 0.F, 0.F, 0.F}});

            const double texW = origW * scale;
            const double texH = origH * scale;
            const double offX = (monW - texW) / 2.0;
            const double offY = (monH - texH) / 2.0;

            CRegion      fullDamage = {0, 0, monW, monH};
            draw(ctx, CTexPassElement::SRenderData{.tex = backgroundTexture, .box = CBox{offX, offY, texW, texH}, .damage = fullDamage}, fullDamage);

            backgroundTexture = fb->getTexture();

            LOG(Log::INFO, "BGTex scaled from {}x{} to {}x{} for monitor {}", origW, origH, monW, monH, pMonitor->m_name);
        }
    }

    // clear the resource after we're done using it
    EventLoop::mgr()->doLater([this] { m_backgroundResource.reset(); });

    // set the animation to start for fading this background in nicely
    pMonitor->m_backgroundOpacity->setValueAndWarp(0.F);
    *pMonitor->m_backgroundOpacity = 1.F;

    return backgroundTexture;
}

void IHyprRenderer::renderBackground(CRenderContext& ctx, PHLMONITOR pMonitor) {
    static auto PRENDERTEX       = CConfigValue<Config::BOOL>("misc:disable_hyprland_logo");
    static auto PBACKGROUNDCOLOR = CConfigValue<Config::INTEGER>("misc:background_color");
    static auto PNOSPLASH        = CConfigValue<Config::BOOL>("misc:disable_splash_rendering");

    if (*PRENDERTEX /* inverted cfg flag */ || pMonitor->m_backgroundOpacity->isBeingAnimated())
        addPassElement(ctx, makeUnique<CClearPassElement>(CClearPassElement::SClearData{CHyprColor(*PBACKGROUNDCOLOR)}));

    if (!*PRENDERTEX) {
        if (!pMonitor->m_background)
            pMonitor->m_background = getBackground(ctx, pMonitor);

        if (!pMonitor->m_background)
            addPassElement(ctx, makeUnique<CClearPassElement>(CClearPassElement::SClearData{CHyprColor(*PBACKGROUNDCOLOR)}));
        else {
            CTexPassElement::SRenderData data;
            const double                 MONRATIO = pMonitor->m_transformedSize.x / pMonitor->m_transformedSize.y;
            const double                 WPRATIO  = pMonitor->m_background->m_size.x / pMonitor->m_background->m_size.y;
            Vector2D                     origin;
            double                       scale = 1.0;

            if (MONRATIO > WPRATIO) {
                scale    = pMonitor->m_transformedSize.x / pMonitor->m_background->m_size.x;
                origin.y = (pMonitor->m_transformedSize.y - pMonitor->m_background->m_size.y * scale) / 2.0;
            } else {
                scale    = pMonitor->m_transformedSize.y / pMonitor->m_background->m_size.y;
                origin.x = (pMonitor->m_transformedSize.x - pMonitor->m_background->m_size.x * scale) / 2.0;
            }

            if (MONRATIO != WPRATIO)
                addPassElement(ctx, makeUnique<CClearPassElement>(CClearPassElement::SClearData{CHyprColor(*PBACKGROUNDCOLOR)}));

            data.box = {origin, pMonitor->m_background->m_size * scale};
            data.a   = pMonitor->m_backgroundOpacity->value();
            data.tex = pMonitor->m_background;
            addPassElement(ctx, makeUnique<CTexPassElement>(std::move(data)));
        }
    }

    if (!*PNOSPLASH) {
        auto monitorSize = pMonitor->m_transformedSize;
        if (!pMonitor->m_splash)
            pMonitor->m_splash = renderSplash([this, pMonitor](auto width, auto height, const auto DATA) { return createTexture(width, height, DATA); }, monitorSize.y / 76,
                                              monitorSize.x, monitorSize.y);

        if (pMonitor->m_splash) {
            CTexPassElement::SRenderData data;
            data.box = {{(monitorSize.x - pMonitor->m_splash->m_size.x) / 2.0, monitorSize.y * 0.98 - pMonitor->m_splash->m_size.y}, pMonitor->m_splash->m_size};
            data.tex = pMonitor->m_splash;
            addPassElement(ctx, makeUnique<CTexPassElement>(std::move(data)));
        }
    }
}

void IHyprRenderer::requestBackgroundResource() {
    if (m_backgroundResource)
        return;

    static auto PNOWALLPAPER    = CConfigValue<Config::BOOL>("misc:disable_hyprland_logo");
    static auto PFORCEWALLPAPER = CConfigValue<Config::INTEGER>("misc:force_default_wallpaper");

    const auto  FORCEWALLPAPER = std::clamp(*PFORCEWALLPAPER, sc<int64_t>(-1), sc<int64_t>(2));

    if (*PNOWALLPAPER)
        return;

    static bool        once    = true;
    static std::string texPath = "wall";

    if (once) {
        // get the adequate tex
        if (FORCEWALLPAPER == -1) {
            std::mt19937_64                 engine(time(nullptr));
            std::uniform_int_distribution<> distribution(0, 2);

            texPath += std::to_string(distribution(engine));
        } else
            texPath += std::to_string(std::clamp(*PFORCEWALLPAPER, sc<int64_t>(0), sc<int64_t>(2)));

        texPath += ".png";

        texPath = resolveAssetPath(texPath);

        once = false;
    }

    if (texPath.empty()) {
        m_backgroundResourceFailed = true;
        return;
    }

    m_backgroundResource = makeAtomicShared<Hyprgraphics::CImageResource>(texPath);

    // doesn't have to be ASP as it's passed
    SP<CMainLoopExecutor> executor = makeShared<CMainLoopExecutor>([this] {
        for (const auto& m : State::monitorState()->monitors()) {
            damageMonitor(m);
        }
    });

    m_backgroundResource->m_events.finished.listenStatic([executor] {
        // this is in the worker thread.
        executor->signal();
    });

    Render::asyncResourceGatherer()->enqueue(m_backgroundResource);
}

std::string IHyprRenderer::resolveAssetPath(const std::string& filename) {
    std::string fullPath;
    for (auto& e : ASSET_PATHS) {
        std::string     p = std::format("{}/hypr/{}", e, filename);
        std::error_code ec;
        if (std::filesystem::exists(p, ec)) {
            fullPath = p;
            break;
        } else
            LOG(Log::DEBUG, "resolveAssetPath: looking at {} unsuccessful: ec {}", filename, ec.message());
    }

    if (fullPath.empty()) {
        m_failedAssetsNo++;
        LOG(Log::ERR, "resolveAssetPath: looking for {} failed (no provider found)", filename);
        return "";
    }

    return fullPath;
}

SP<ITexture> IHyprRenderer::loadAsset(const std::string& filename) {

    const std::string fullPath = resolveAssetPath(filename);

    if (fullPath.empty())
        return m_missingAssetTexture;

    const auto CAIROSURFACE = cairo_image_surface_create_from_png(fullPath.c_str());

    if (!CAIROSURFACE) {
        m_failedAssetsNo++;
        LOG(Log::ERR, "loadAsset: failed to load {} (corrupt / inaccessible / not png)", fullPath);
        return m_missingAssetTexture;
    }

    auto tex = createTexture(CAIROSURFACE);

    cairo_surface_destroy(CAIROSURFACE);

    return tex;
}

SP<ITexture> IHyprRenderer::getBlurTexture(PHLMONITORREF pMonitor) {
    return pMonitor->resources()->m_blurFB->getTexture();
}

SP<ITexture> IHyprRenderer::getBlurTexture(CRenderContext& ctx) {
    if (ctx.sceneResources())
        return ctx.sceneResources()->blurTexture();
    return ctx.m_data.pMonitor ? getBlurTexture(ctx.m_data.pMonitor) : nullptr;
}

SP<IFramebuffer> IHyprRenderer::getWorkBuffer(CRenderContext& ctx, std::optional<Vector2D> size) {
    const auto resources = ctx.m_data.pMonitor->resources();
    if (ctx.sceneResources() && ctx.sceneResources()->bufferDescription()) {
        const auto& description = *ctx.sceneResources()->bufferDescription();
        return ctx.sceneResources()->prepareWorkBuffer(resources->getUnusedWorkBuffer(description.format, description.imageDescription, size));
    }

    auto framebuffer = size ? resources->getUnusedWorkBuffer(*size) : resources->getUnusedWorkBuffer();
    return ctx.sceneResources() ? ctx.sceneResources()->prepareWorkBuffer(std::move(framebuffer)) : framebuffer;
}

bool IHyprRenderer::shouldUseNewBlurOptimizations(CRenderContext& ctx, PHLLS pLayer, PHLWINDOW pWindow) {
    static auto PBLURNEWOPTIMIZE = CConfigValue<Config::BOOL>("decoration:blur:new_optimizations");
    static auto PBLURXRAY        = CConfigValue<Config::BOOL>("decoration:blur:xray");

    if (ctx.readOnlyEffects() ? !ctx.sceneResources()->canPrecomputeBlur() : !getBlurTexture(ctx))
        return false;

    if (blurProviderRequiresLiveBlur())
        return false;

    if (pWindow && pWindow->m_ruleApplicator->xray().hasValue() && !pWindow->m_ruleApplicator->xray().valueOrDefault())
        return false;

    if (pLayer && pLayer->m_ruleApplicator->xray().valueOrDefault() == 0)
        return false;

    if ((*PBLURNEWOPTIMIZE && pWindow && !pWindow->isFloating() && !pWindow->presentation().onSpecialWorkspace()) || *PBLURXRAY)
        return true;

    if ((pLayer && pLayer->m_ruleApplicator->xray().valueOrDefault() == 1) || (pWindow && pWindow->m_ruleApplicator->xray().valueOrDefault()))
        return true;

    return false;
}

void IHyprRenderer::initMissingAssetTexture() {

    const auto CAIROSURFACE = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 512, 512);
    const auto CAIRO        = cairo_create(CAIROSURFACE);

    cairo_set_antialias(CAIRO, CAIRO_ANTIALIAS_NONE);
    cairo_save(CAIRO);
    cairo_set_source_rgba(CAIRO, 0, 0, 0, 1);
    cairo_set_operator(CAIRO, CAIRO_OPERATOR_SOURCE);
    cairo_paint(CAIRO);
    cairo_set_source_rgba(CAIRO, 1, 0, 1, 1);
    cairo_rectangle(CAIRO, 256, 0, 256, 256);
    cairo_fill(CAIRO);
    cairo_rectangle(CAIRO, 0, 256, 256, 256);
    cairo_fill(CAIRO);
    cairo_restore(CAIRO);

    cairo_surface_flush(CAIROSURFACE);

    auto tex = createTexture(CAIROSURFACE);

    cairo_surface_destroy(CAIROSURFACE);
    cairo_destroy(CAIRO);

    m_missingAssetTexture = tex;
}

void IHyprRenderer::initAssets() {
    initMissingAssetTexture();

    m_screencopyDeniedTexture = renderText("Permission denied to share screen", Colors::WHITE, 20);
}

SP<ITexture> IHyprRenderer::renderText(const std::string& text, CHyprColor col, int pt, bool italic, const std::string& fontFamily, int maxWidth, int weight) {
    static auto           FONT = CConfigValue<std::string>("misc:font_family");

    const auto            FONTFAMILY = fontFamily.empty() ? *FONT : fontFamily;
    const auto            FONTSIZE   = pt;
    const auto            COLOR      = col;

    PangoFontMap*         fontMap    = pango_cairo_font_map_get_default();
    PangoContext*         context    = pango_font_map_create_context(fontMap);
    PangoLayout*          layoutText = pango_layout_new(context);
    PangoFontDescription* pangoFD    = pango_font_description_new();
    g_object_unref(context);

    pango_font_description_set_family_static(pangoFD, FONTFAMILY.c_str());
    pango_font_description_set_absolute_size(pangoFD, FONTSIZE * PANGO_SCALE);
    pango_font_description_set_style(pangoFD, italic ? PANGO_STYLE_ITALIC : PANGO_STYLE_NORMAL);
    pango_font_description_set_weight(pangoFD, sc<PangoWeight>(weight));
    pango_layout_set_font_description(layoutText, pangoFD);
    pango_layout_set_text(layoutText, text.c_str(), -1);

    if (maxWidth > 0) {
        pango_layout_set_width(layoutText, maxWidth * PANGO_SCALE);
        pango_layout_set_ellipsize(layoutText, PANGO_ELLIPSIZE_END);
    }

    PangoRectangle rectInk = {}, rectLog = {};
    pango_layout_get_pixel_extents(layoutText, &rectInk, &rectLog);
    int  textW = std::max(rectLog.width, rectInk.x + rectInk.width);
    int  textH = std::max(rectLog.height, rectInk.y + rectInk.height);

    auto CAIROSURFACE = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, textW, textH);
    auto CAIRO        = cairo_create(CAIROSURFACE);

    cairo_set_source_rgba(CAIRO, COLOR.r, COLOR.g, COLOR.b, COLOR.a);
    cairo_move_to(CAIRO, 0, 0);
    pango_cairo_show_layout(CAIRO, layoutText);

    pango_font_description_free(pangoFD);
    g_object_unref(layoutText);

    cairo_surface_flush(CAIROSURFACE);
    auto tex = createTexture(CAIROSURFACE);

    cairo_destroy(CAIRO);
    cairo_surface_destroy(CAIROSURFACE);

    return tex;
}

SP<ITexture> IHyprRenderer::renderText(Hyprgraphics::CTextResource::STextResourceData&& data) {
    auto res = makeAtomicShared<Hyprgraphics::CTextResource>(std::move(data));
    Render::asyncResourceGatherer()->enqueue(res);
    Render::asyncResourceGatherer()->await(res);

    if (!res->m_asset.cairoSurface)
        return nullptr;

    return createTexture(res->m_asset.pixelSize.x, res->m_asset.pixelSize.y, res->m_asset.cairoSurface->data());
}

void IHyprRenderer::ensureLockTexturesRendered(bool load) {
    static bool loaded = false;

    if (loaded == load)
        return;

    loaded = load;

    if (load) {
        // this will cause a small hitch. I don't think we can do much, other than wasting VRAM and having this loaded all the time.
        m_lockDeadTexture  = loadAsset("lockdead.png");
        m_lockDead2Texture = loadAsset("lockdead2.png");
        m_lockDead3Texture = loadAsset("lockdead.png");

        const auto VT = Core::compositor()->getVTNr();

        m_lockTtyTextTexture = renderText(std::format("Running on tty {}", VT.has_value() ? std::to_string(*VT) : "unknown"), CHyprColor{0.9F, 0.9F, 0.9F, 0.7F}, 20, true);
    } else {
        m_lockDeadTexture.reset();
        m_lockDead2Texture.reset();
        m_lockDead3Texture.reset();
        m_lockTtyTextTexture.reset();
    }
}

void IHyprRenderer::renderLockscreen(CRenderContext& ctx, PHLMONITOR pMonitor, const Time::steady_tp& now, const CBox& geometry) {
    TRACY_GPU_ZONE("RenderLockscreen");

    const bool LOCKED = SessionLock::mgr()->isSessionLocked();
    if (!LOCKED) {
        ensureLockTexturesRendered(false);
        return;
    }

    const bool RENDERPRIMER = SessionLock::mgr()->shallConsiderLockMissing() || SessionLock::mgr()->clientLocked();
    if (RENDERPRIMER)
        renderSessionLockPrimer(ctx, pMonitor);

    const auto PSLS              = SessionLock::mgr()->getSessionLockSurfaceForMonitor(pMonitor->m_id);
    const bool RENDERLOCKMISSING = PSLS.expired() && SessionLock::mgr()->shallConsiderLockMissing();

    ensureLockTexturesRendered(RENDERLOCKMISSING);

    if (RENDERLOCKMISSING)
        renderSessionLockMissing(ctx, pMonitor);
    else if (PSLS) {
        renderSessionLockSurface(ctx, PSLS, pMonitor, now);
        SessionLock::mgr()->onLockscreenRenderedOnMonitor(pMonitor->m_id);

        // render layers and then their popups for abovelock rule
        for (auto const& lsl : pMonitor->m_layerSurfaceLayers) {
            for (auto const& ls : lsl) {
                renderLayer(ctx, ls.lock(), pMonitor, now, false, true);
            }
        }
        for (auto const& lsl : pMonitor->m_layerSurfaceLayers) {
            for (auto const& ls : lsl) {
                renderLayer(ctx, ls.lock(), pMonitor, now, true, true);
            }
        }
    }
}

void IHyprRenderer::renderSessionLockPrimer(CRenderContext& ctx, PHLMONITOR pMonitor) {
    static auto PSESSIONLOCKXRAY = CConfigValue<Config::BOOL>("misc:session_lock_xray");
    if (*PSESSIONLOCKXRAY)
        return;

    CRectPassElement::SRectData data;
    data.color = CHyprColor(0, 0, 0, 1.f);
    data.box   = CBox{{}, pMonitor->m_transformedSize};

    addPassElement(ctx, makeUnique<CRectPassElement>(data));
}

void IHyprRenderer::renderSessionLockMissing(CRenderContext& ctx, PHLMONITOR pMonitor) {
    if (Core::compositor()->m_startLocked && !Core::compositor()->m_startLockedCommand.empty())
        return;

    const bool ANY_PRESENT = SessionLock::mgr()->anySessionLockSurfacesPresent();

    // ANY_PRESENT: render image2, without instructions. Lock still "alive", unless texture dead
    // else: render image, with instructions. Lock is gone.
    CBox                         monbox = {{}, pMonitor->m_transformedSize};
    CTexPassElement::SRenderData data;
    if (Core::compositor()->m_startLocked && Core::compositor()->m_startLockedCommand.empty())
        data.tex = m_lockDead3Texture;
    else
        data.tex = (ANY_PRESENT) ? m_lockDead2Texture : m_lockDeadTexture;
    data.box = monbox;
    data.a   = 1;

    addPassElement(ctx, makeUnique<CTexPassElement>(data));

    if (!ANY_PRESENT && m_lockTtyTextTexture) {
        // also render text for the tty number
        CBox texbox = {{}, m_lockTtyTextTexture->m_size};
        data.tex    = m_lockTtyTextTexture;
        data.box    = texbox;

        addPassElement(ctx, makeUnique<CTexPassElement>(std::move(data)));
    }
}

bool IHyprRenderer::beginRender(PHLMONITOR pMonitor, CRegion& damage, eRenderMode mode, SP<IHLBuffer> buffer, SP<IFramebuffer> fb, bool simple, const SRenderOptions& options,
                                std::optional<Monitor::CDamageRing::CTransaction>* damageTransaction) {
    if (m_context.active()) {
        LOG(Log::ERR, "Cannot begin rendering while a render context is active");
        return false;
    }

    const auto RESOURCES = pMonitor->resources();
    if (!m_context.begin(options.sceneResources ? options.sceneResources : RESOURCES->sceneResources()))
        return false;

    bool              started = false;
    const CScopeGuard cleanup([&] {
        if (!started)
            abortRender();
    });

    if (m_context.readOnlyEffects()) {
        if (mode == RENDER_MODE_NORMAL || (mode == RENDER_MODE_FULL_FAKE ? !fb : !buffer)) {
            LOG(Log::ERR, "Isolated scene resources require an offscreen destination");
            return false;
        }
        initRender();
        if (!RESOURCES->prepareSceneResources(*m_context.sceneResources()))
            return false;
    }

    m_context.m_mode                    = mode;
    m_context.m_data.pMonitor           = pMonitor;
    m_context.m_data.mouseZoomFactor    = options.mouseZoomFactor;
    m_context.m_data.mouseZoomUseMouse  = options.mouseZoomUseMouse;
    m_context.m_data.useNearestNeighbor = options.useNearestNeighbor;

    if (simple) {
        m_context.m_data.fbSize = fb ? fb->m_size : buffer->m_texture->m_size;
        setProjectionType(m_context, RPT_EXPORT);
    } else
        setProjectionType(m_context, RPT_MONITOR);

    if (m_context.readOnlyEffects())
        damage = CRegion{CBox{{}, simple ? m_context.m_data.fbSize : pMonitor->m_transformedSize}};

    const bool HAS_MIRROR_FB = RESOURCES->hasMirrorFB();

    if (!m_context.readOnlyEffects() && HAS_MIRROR_FB && !RESOURCES->shouldKeepMirrorFB())
        RESOURCES->releaseMirrorFB();

    if (m_context.m_mode == RENDER_MODE_FULL_FAKE) {
        started = beginFullFakeRenderInternal(m_context, pMonitor, damage, fb, simple);
        return started;
    }

    int bufferAge = 0;

    if (!buffer) {
        if (m_context.m_mode == RENDER_MODE_TO_OVERLAY) {
            const auto plane = pMonitor->m_output->getOverlayPlane();
            if (!plane.has_value() || !plane->swapchain) {
                LOG(Log::ERR, "Failed to acquire overlay swapchain for {}", pMonitor->m_name);
                return false;
            }
            LOG(Log::TRACE, "Got overlay swapchain for {}, plane id={}", pMonitor->m_name, plane->id);
            pMonitor->m_state.updateSwapchain(plane->swapchain, true);
            m_context.m_currentBuffer            = plane->swapchain->next(&bufferAge);
            m_context.m_overlaySwapchainAcquired = true;
            addPassElement(m_context, makeUnique<CClearPassElement>(CClearPassElement::SClearData{CHyprColor{0, 0, 0, 0}}));
        } else {
            m_context.m_currentBuffer     = pMonitor->m_output->swapchain->next(&bufferAge);
            m_context.m_swapchainAcquired = true;
        }

        if (!m_context.m_currentBuffer) {
            LOG(Log::ERR, "Failed to acquire swapchain buffer for {}", pMonitor->m_name);
            return false;
        }
    } else
        m_context.m_currentBuffer = buffer;

    initRender();

    if (!initRenderBuffer(m_context, m_context.m_currentBuffer, pMonitor->m_output->state->state().drmFormat)) {
        LOG(Log::ERR, "failed to start a render pass for output {}, no RBO could be obtained", pMonitor->m_name);
        return false;
    }

    std::optional<Monitor::CDamageRing::CTransaction> transaction;
    if (m_context.m_mode == RENDER_MODE_NORMAL) {
        transaction.emplace(pMonitor->m_damage.beginTransaction());
        damage = transaction->getBufferDamage(bufferAge);

        if (pMonitor->needsACopyFB())
            damage.add(pMonitor->resources()->pendingMirrorFBDamage());
    } else if (m_context.m_mode == RENDER_MODE_TO_OVERLAY) {
        // same damage ring handling as the primary plane: the transaction takes the
        // ring's current damage out and getBufferDamage() asks for everything the
        // reused buffer still shows. the transaction is kept open in
        // m_overlayTransaction instead of being committed here: commitOverlayRender
        // (called after the pass ran) feeds the drawn damage back and commits, while
        // abortOverlayRender rolls back if the render was aborted.
        m_overlayTransaction.emplace(pMonitor->m_overlayDamage.beginTransaction());
        damage = m_overlayTransaction->getBufferDamage(bufferAge);
    }

    const auto res = beginRenderInternal(m_context, pMonitor, damage, simple);
    if (!res)
        return false;

    static bool initial = true;
    if (initial) {
        initAssets();
        initial = false;
    }

    if (transaction) {
        if (damageTransaction)
            *damageTransaction = std::move(transaction);
        else
            transaction->commit();
    }

    started = true;
    return true;
}

void IHyprRenderer::commitOverlayRender(PHLMONITOR pMonitor, const CRegion& drawnDamage) {
    if (!m_overlayTransaction)
        return;

    // the transaction holds the ring damage taken at begin time; putting it back
    // into the ring's current set makes it part of the rotation below.
    m_overlayTransaction->rollback();
    m_overlayTransaction.reset();

    // feed the damage the pass actually drew back into the ring. a reused buffer
    // must be fully redrawn, and the pass only covers what was asked for.
    pMonitor->m_overlayDamage.damage(drawnDamage);

    // rotate current (taken + drawn) into the ring history
    pMonitor->m_overlayDamage.rotate();
}

void IHyprRenderer::abortOverlayRender() {
    if (!m_overlayTransaction)
        return;

    // the buffer was not submitted: put the taken damage back so the next frame retries
    m_overlayTransaction->rollback();
    m_overlayTransaction.reset();
}

bool IHyprRenderer::renderOverlayPass(PHLMONITOR pMonitor, const Time::steady_tp& now, const SRenderOptions& options) {
    CRegion overlayDamage;
    CBox    overlayRenderBox = {0, 0, sc<int>(pMonitor->m_transformedSize.x), sc<int>(pMonitor->m_transformedSize.y)};
    if (!beginRender(pMonitor, overlayDamage, RENDER_MODE_TO_OVERLAY, {}, nullptr, false, options)) {
        LOG(Log::ERR, "renderer: couldn't beginRender() to overlay!");
        // avoid stale content on the plane
        const auto& plane = pMonitor->m_output->getOverlayPlane();
        if (plane.has_value()) {
            pMonitor->m_output->state->setPlaneEnabled(plane->index, false);
        }
        return false;
    }

    renderWorkspace(m_context, pMonitor, pMonitor->m_activeWorkspace, now, overlayRenderBox, RL_OVERLAY);
    const auto overlayResult = endRender();
    commitOverlayRender(pMonitor, overlayResult.finalDamage);
    return true;
}

void IHyprRenderer::abortRender() {
    if (!m_context.active())
        return;

    abortOverlayRender();

    if (m_context.m_swapchainAcquired)
        m_context.m_data.pMonitor->m_output->swapchain->rollback();

    if (m_context.m_overlaySwapchainAcquired) {
        const auto plane = m_context.m_data.pMonitor->m_output->getOverlayPlane();
        if (plane.has_value() && plane->swapchain)
            plane->swapchain->rollback();
    }

    finishRender();
}

void IHyprRenderer::syncPendingBufferUses() {
    ;
}

void IHyprRenderer::finishRender() {
    if (m_context.m_currentRenderbuffer)
        m_context.m_currentRenderbuffer->unbind();
    m_context.reset();
}

CRenderContext& IHyprRenderer::context() {
    return m_context;
}

void IHyprRenderer::setDamage(CRenderContext& ctx, const CRegion& damage_, std::optional<CRegion> finalDamage) {
    ctx.m_data.damage.set(damage_);
    ctx.m_data.finalDamage.set(finalDamage.value_or(damage_));
}

static Mat3x3 getFBProjection(PHLMONITORREF pMonitor, const Vector2D& size) {
    if (pMonitor->m_transform == WL_OUTPUT_TRANSFORM_NORMAL)
        return Mat3x3::identity();

    const Vector2D tfmd = pMonitor->m_transform % 2 == 1 ? Vector2D{size.y, size.x} : size;
    return Mat3x3::identity().translate(size / 2.0).transform(Math::wlTransformToHyprutils(pMonitor->m_transform)).translate(-tfmd / 2.0);
}

void IHyprRenderer::setProjectionType(CRenderContext& ctx, const Vector2D& fbSize) {
    ctx.m_data.fbSize = fbSize;
    setProjectionType(ctx, RPT_FB);
}

void IHyprRenderer::setProjectionType(CRenderContext& ctx, eRenderProjectionType projectionType) {
    ctx.m_data.projectionType = projectionType;
    switch (projectionType) {
        case RPT_MONITOR:
        case RPT_EXPORT: ctx.m_data.targetProjection = Mat3x3::identity(); break;
        case RPT_OUTPUT: ctx.m_data.targetProjection = ctx.m_data.pMonitor->getTransformMatrix(); break;
        case RPT_FB: ctx.m_data.targetProjection = getFBProjection(ctx.m_data.pMonitor, ctx.m_data.fbSize); break;
        default: UNREACHABLE();
    }
}

Mat3x3 IHyprRenderer::getBoxProjection(CRenderContext& ctx, const CBox& box, std::optional<eTransform> transform) {
    return ctx.m_data.targetProjection.projectBox(box, transform.value_or(HYPRUTILS_TRANSFORM_NORMAL), box.rot);
}

Mat3x3 IHyprRenderer::projectBoxToTarget(CRenderContext& ctx, const CBox& box, std::optional<eTransform> transform) {
    const auto TARGET_SIZE = ctx.m_data.projectionType == RPT_MONITOR ? ctx.m_data.pMonitor->m_transformedSize : ctx.m_data.fbSize;
    const auto OUTPUT_PROJECTION =
        ctx.m_data.projectionType == RPT_OUTPUT ? ctx.m_data.pMonitor->getScaleMatrix() : Mat3x3::outputProjection(TARGET_SIZE, HYPRUTILS_TRANSFORM_NORMAL);

    return OUTPUT_PROJECTION.copy().multiply(getBoxProjection(ctx, box, transform));
}

SP<IFramebuffer> IHyprRenderer::blurMainFramebuffer(CRenderContext& ctx, float strength, const CRegion& originalDamage, const SBlurContext& context) {
    const auto renderTarget = ctx.m_data.currentFB;
    const auto blurSource   = !ctx.m_backdropCaptures.empty() && ctx.m_backdropCaptures.back().framebuffer ? ctx.m_backdropCaptures.back().framebuffer : renderTarget;

    if (!blurSource || !blurSource->getTexture()) {
        LOG(Log::ERR, "BUG THIS: null fb texture while attempting to blur main fb?! (introspection off?!)");
        if (ctx.sceneResources())
            return ctx.sceneResources()->blurTexture() ? ctx.sceneResources()->blurFramebuffer() : nullptr;
        return ctx.m_data.pMonitor->resources()->m_blurFB;
    }

    auto guard = bindTempFB(ctx, renderTarget); // blurFramebuffer messes with FB bindings
    return blurFramebuffer(ctx, blurSource, strength, originalDamage, context);
}

void IHyprRenderer::beginBackdropScope(CRenderContext& ctx, SP<SBackdropScope> scope) {
    RASSERT(scope, "Cannot begin a null backdrop scope");

    SP<IFramebuffer> backdrop;
    if (scope->required && !scope->damage.empty() && ctx.m_data.currentFB && ctx.m_data.currentFB->getTexture()) {
        backdrop = getWorkBuffer(ctx);
        if (backdrop) {
            const auto                   renderTarget = ctx.m_data.currentFB;
            const auto                   backend      = glBackend();
            const auto                   savedBlend   = backend && backend->blendEnabled();

            GL::CFramebufferBindingGuard bindings{backend};
            auto                         state = ctx.saveDrawState();
            CScopeGuard                  restoreBlend{[this, savedBlend] { blend(savedBlend); }};
            bindFB(ctx, backdrop);

            CRegion copyDamage = scope->damage.copy();
            expandBlurDamage(copyDamage);
            copyDamage.intersect(CBox{{}, ctx.m_data.pMonitor->m_transformedSize});

            ctx.m_data.damage             = copyDamage;
            ctx.m_data.renderModif        = {};
            ctx.m_data.useNearestNeighbor = true;
            blend(false);
            renderOffToMain(ctx, renderTarget);
        } else {
            static bool warned = false;
            if (!warned) {
                warned = true;
                LOG(Log::WARN, "Failed to allocate a clean backdrop buffer; live blur will include the current window's rendered content");
            }
        }
    }

    ctx.m_backdropCaptures.emplace_back(CRenderContext::SBackdropCapture{.scope = std::move(scope), .framebuffer = std::move(backdrop)});
}

void IHyprRenderer::endBackdropScope(CRenderContext& ctx, SP<SBackdropScope> scope) {
    RASSERT(!ctx.m_backdropCaptures.empty() && ctx.m_backdropCaptures.back().scope == scope, "Unbalanced runtime backdrop scope");
    ctx.m_backdropCaptures.pop_back();
}

void IHyprRenderer::scheduleFrameForAnimatedBlur(CRenderContext& ctx, const CRegion& damage, bool usesPrecomputedBlur) {
    const auto monitor = ctx.m_data.pMonitor;
    if (ctx.readOnlyEffects() || ctx.m_mode != RENDER_MODE_NORMAL || !monitor || monitor->isMirror() || damage.empty())
        return;

    if (usesPrecomputedBlur)
        monitor->m_blurFBDirty = true;

    monitor->addDamage(damage);
}

void IHyprRenderer::preBlurForCurrentMonitor(CRenderContext& ctx, const CRegion& fakeDamage) {
    const auto blurredFB   = blurMainFramebuffer(ctx, 1, fakeDamage);
    const auto blurredTex  = blurredFB ? blurredFB->getTexture() : nullptr;
    const auto resources   = ctx.sceneResources();
    const auto destination = resources ? resources->blurFramebuffer() : ctx.m_data.pMonitor->resources()->m_blurFB;
    if (!blurredTex || !destination || !destination->isAllocated())
        return;

    // render onto blurFB
    {
        auto guard = bindTempFB(ctx, destination);

        draw(ctx, CClearPassElement::SClearData{{0, 0, 0, 0}});

        draw(ctx,
             CTexPassElement::SRenderData{
                 .tex    = blurredTex,
                 .box    = CBox{0, 0, ctx.m_data.pMonitor->m_transformedSize.x, ctx.m_data.pMonitor->m_transformedSize.y},
                 .damage = fakeDamage,
             },
             fakeDamage); // .noAA = true
    }

    if (resources)
        resources->completePreBlur();
    else {
        ctx.m_data.pMonitor->m_blurFBDirty        = false;
        ctx.m_data.pMonitor->m_blurFBShouldRender = false;
    }
}

static bool isSDR2HDR(CRenderContext& ctx, const NColorManagement::SImageDescription& imageDescription, const NColorManagement::SImageDescription& targetImageDescription) {
    // might be too strict
    return (imageDescription.transferFunction == NColorManagement::CM_TRANSFER_FUNCTION_SRGB ||
            imageDescription.transferFunction == NColorManagement::CM_TRANSFER_FUNCTION_GAMMA22) &&
        (targetImageDescription.transferFunction == NColorManagement::CM_TRANSFER_FUNCTION_ST2084_PQ ||
         targetImageDescription.transferFunction == NColorManagement::CM_TRANSFER_FUNCTION_HLG ||
         (targetImageDescription.transferFunction == NColorManagement::CM_TRANSFER_FUNCTION_EXT_LINEAR &&
          ctx.m_data.pMonitor->m_imageDescription->value().transferFunction == NColorManagement::CM_TRANSFER_FUNCTION_ST2084_PQ));
}

SCMSettings IHyprRenderer::getCMSettings(CRenderContext& ctx, const NColorManagement::PImageDescription imageDescription,
                                         const NColorManagement::PImageDescription targetImageDescription, SP<CWLSurfaceResource> surface, bool modifySDR, float sdrMinLuminance,
                                         int sdrMaxLuminance, bool shouldUseSurface) {
    const auto srcId = imageDescription->id();
    const auto dstId = targetImageDescription->id();
    void*      sPtr  = shouldUseSurface ? ctx.m_data.surface.get() : nullptr;

    for (auto const& entry : ctx.m_cmSettingsCache) {
        if (entry.srcDescId == srcId && entry.dstDescId == dstId && entry.surfacePtr == sPtr && entry.modifySDR == modifySDR && entry.sdrMinLuminance == sdrMinLuminance &&
            entry.sdrMaxLuminance == sdrMaxLuminance)
            return entry.settings;
    }

    const auto                          sdrEOTF = NTransferFunction::fromConfig();
    NColorManagement::eTransferFunction srcTF;

    int                                 tonemapMode = shouldUseSurface && ctx.m_data.currentWindow ? ctx.m_data.currentWindow->m_ruleApplicator->tonemap().valueOr(1) : 1;
    if (ctx.m_captureTonemap)
        tonemapMode = 1;

    if (shouldUseSurface && ctx.m_data.surface.valid() &&
        (imageDescription->value().transferFunction == CM_TRANSFER_FUNCTION_GAMMA22 || imageDescription->value().transferFunction == CM_TRANSFER_FUNCTION_SRGB)) {
        if (ctx.m_data.surface->m_colorManagement.valid()) {
            if (sdrEOTF == NTransferFunction::TF_FORCED_GAMMA22 && imageDescription->value().transferFunction == NColorManagement::eTransferFunction::CM_TRANSFER_FUNCTION_SRGB)
                srcTF = NColorManagement::eTransferFunction::CM_TRANSFER_FUNCTION_GAMMA22;
            else
                srcTF = imageDescription->value().transferFunction;
        } else if (sdrEOTF == NTransferFunction::TF_SRGB)
            srcTF = NColorManagement::eTransferFunction::CM_TRANSFER_FUNCTION_SRGB;
        else if (sdrEOTF == NTransferFunction::TF_GAMMA22 || sdrEOTF == NTransferFunction::TF_FORCED_GAMMA22)
            srcTF = NColorManagement::eTransferFunction::CM_TRANSFER_FUNCTION_GAMMA22;
        else
            srcTF = imageDescription->value().transferFunction;
    } else
        srcTF = imageDescription->value().transferFunction;

    const bool  needsSDRmod     = modifySDR && isSDR2HDR(ctx, imageDescription->value(), targetImageDescription->value());
    const float maxLuminance    = imageDescription->value().getContentMaxLuminance(imageDescription->value().luminances.max > 0 ? imageDescription->value().luminances.max :
                                                                                                                                  imageDescription->value().luminances.reference);
    const auto  dstMaxLuminance = targetImageDescription->value().luminances.max > 0 ? targetImageDescription->value().luminances.max : 10000;

    auto        matrix = imageDescription->getPrimaries()->convertMatrix(targetImageDescription->getPrimaries());
    auto        toXYZ  = targetImageDescription->getPrimaries()->value().toXYZ();

    const bool  needsMod = needsSDRmod &&
        ((ctx.m_data.pMonitor->m_sdrSaturation > 0 && ctx.m_data.pMonitor->m_sdrSaturation != 1.0f) ||
         (ctx.m_data.pMonitor->m_sdrBrightness > 0 && ctx.m_data.pMonitor->m_sdrBrightness != 1.0f));

    const float srcTFMin = imageDescription->value().getTFMinLuminance(needsSDRmod ? sdrMinLuminance : -1);
    const float srcTFMax = imageDescription->value().getTFMaxLuminance(needsSDRmod ? sdrMaxLuminance : -1);

    // in HDR, we need to map the sources reference white onto the target by scaling srcTFRange
    const bool SRC_IS_HDR = srcTF == NColorManagement::CM_TRANSFER_FUNCTION_ST2084_PQ || srcTF == NColorManagement::CM_TRANSFER_FUNCTION_HLG ||
        srcTF == NColorManagement::CM_TRANSFER_FUNCTION_EXT_LINEAR;
    const float SRC_REF = SRC_IS_HDR ? sc<float>(std::max(1U, imageDescription->value().luminances.reference)) : imageDescription->value().getTFRefLuminance();

    // HDR -> SDR captures of an HDR output: map the output's SDR black and white to the capture's, like the mirror copy
    const auto& MON_DESC   = ctx.m_data.pMonitor->m_imageDescription->value();
    const auto  DST_TF     = targetImageDescription->value().transferFunction;
    const bool  ANCHOR_SDR = ctx.m_captureTonemap && SRC_IS_HDR && MON_DESC.transferFunction == NColorManagement::CM_TRANSFER_FUNCTION_ST2084_PQ &&
        (DST_TF == NColorManagement::CM_TRANSFER_FUNCTION_SRGB || DST_TF == NColorManagement::CM_TRANSFER_FUNCTION_GAMMA22);
    const float SDR_WHITE          = sc<float>(std::max(1, sdrMaxLuminance));
    const float DST_REF            = sc<float>(targetImageDescription->value().luminances.reference);
    const float REF_SCALE          = needsSDRmod ? 1.F : ANCHOR_SDR ? sc<float>(std::max(1U, MON_DESC.luminances.reference)) / SRC_REF * DST_REF / SDR_WHITE : DST_REF / SRC_REF;
    const float SRC_MAX            = SRC_IS_HDR ? maxLuminance : srcTFMax;
    const float scaledMaxLuminance = SRC_MAX * REF_SCALE;

    const bool  needsTonemap = scaledMaxLuminance >= dstMaxLuminance * 1.01;

    // map black and reference white to the output. Linear work buffers start at 0, use the black level of the final output there
    const bool  IS_BT1886  = srcTF == NColorManagement::CM_TRANSFER_FUNCTION_BT1886;
    const bool  MAP_BLACK  = !needsSDRmod && (IS_BT1886 || srcTF == NColorManagement::CM_TRANSFER_FUNCTION_SRGB || srcTF == NColorManagement::CM_TRANSFER_FUNCTION_GAMMA22);
    const auto  BLACK_DESC = MAP_BLACK && targetImageDescription->value().transferFunction == NColorManagement::CM_TRANSFER_FUNCTION_EXT_LINEAR ?
        ctx.m_data.pMonitor->m_imageDescription :
        targetImageDescription;
    const float SRC_MIN    = MAP_BLACK ? BLACK_DESC->value().getTFMinLuminance() : srcTFMin * REF_SCALE;
    const float SRC_MAX_NITS =
        MAP_BLACK ? NColorManagement::mapBlackAndRefWhite(srcTFMin, srcTFMax, SRC_REF, SRC_MIN, targetImageDescription->value().luminances.reference) : srcTFMax * REF_SCALE;
    const auto MIRROR_TEX = ctx.m_data.mainFB ? ctx.m_data.mainFB->getMirrorTexture() : nullptr;

    auto       result = SCMSettings{
        .sourceTF        = srcTF,
        .targetTF        = targetImageDescription->value().transferFunction,
        .mirrorTF        = MIRROR_TEX && MIRROR_TEX->m_imageDescription ? MIRROR_TEX->m_imageDescription->value().transferFunction : NColorManagement::CM_TRANSFER_FUNCTION_SRGB,
        .srcTFRange      = {.min = SRC_MIN, .max = SRC_MAX_NITS},
        .dstTFRange      = {.min = ANCHOR_SDR ? std::max(0.F, sdrMinLuminance) * DST_REF / SDR_WHITE :
                                                targetImageDescription->value().getTFMinLuminance(needsSDRmod ? sdrMinLuminance : -1),
                            .max = targetImageDescription->value().getTFMaxLuminance(needsSDRmod ? sdrMaxLuminance : -1)},
        .bt1886Black     = IS_BT1886 ? std::pow(srcTFMin / srcTFMax, 1.F / 2.4F) : 0.F,
        .dstRefLuminance = targetImageDescription->value().luminances.reference,
        .convertMatrix   = matrix.mat(),

        .needsTonemap            = tonemapMode != 0 && needsTonemap,
        .tonemapMode             = tonemapMode,
        .maxLuminance            = needsTonemap && tonemapMode == 2 ? dstMaxLuminance : scaledMaxLuminance,
        .dstMaxLuminance         = dstMaxLuminance,
        .dstPrimaries2XYZ        = toXYZ.mat(),
        .needsSDRmod             = needsMod,
        .sdrSaturation           = needsSDRmod && ctx.m_data.pMonitor->m_sdrSaturation > 0 ? ctx.m_data.pMonitor->m_sdrSaturation : 1.0f,
        .sdrBrightnessMultiplier = needsSDRmod && ctx.m_data.pMonitor->m_sdrBrightness > 0 ? ctx.m_data.pMonitor->m_sdrBrightness : 1.0f,
    };

    ctx.m_cmSettingsCache.push_back({
        .srcDescId       = srcId,
        .dstDescId       = dstId,
        .surfacePtr      = sPtr,
        .modifySDR       = modifySDR,
        .sdrMinLuminance = sdrMinLuminance,
        .sdrMaxLuminance = sdrMaxLuminance,
        .settings        = result,
    });

    return result;
}

void IHyprRenderer::renderMirrored(CRenderContext& ctx) {
    auto monitor  = ctx.m_data.pMonitor;
    auto mirrored = monitor->m_mirrorOf;

    // saveBufferForMirror should create it
    if (!mirrored->resources()->hasMirrorFB())
        return;

    const double scale  = std::min(monitor->m_transformedSize.x / mirrored->m_transformedSize.x, monitor->m_transformedSize.y / mirrored->m_transformedSize.y);
    CBox         monbox = {0, 0, mirrored->m_transformedSize.x * scale, mirrored->m_transformedSize.y * scale};

    monbox.x = (monitor->m_transformedSize.x - monbox.w) / 2;
    monbox.y = (monitor->m_transformedSize.y - monbox.h) / 2;

    const auto MIRROR_TEX = mirrored->resources()->getMirrorTexture();

    addPassElement(ctx, makeUnique<CClearPassElement>(CClearPassElement::SClearData{CHyprColor(0, 0, 0, 0)}));

    CTexPassElement::SRenderData data;
    data.tex = MIRROR_TEX;
    data.box = monbox;

    addPassElement(ctx, makeUnique<CTexPassElement>(std::move(data)));
}

void IHyprRenderer::renderMonitor(PHLMONITOR pMonitor, bool commit) {
    if (m_renderingMonitor || m_context.active() || !pMonitor)
        return;

    // Hooks outside a render session must not re-enter monitor orchestration.
    m_renderingMonitor = true;
    const CScopeGuard                            monitorRenderGuard([this] { m_renderingMonitor = false; });

    static std::chrono::steady_clock::time_point renderStart        = std::chrono::steady_clock::now();
    static std::chrono::steady_clock::time_point renderStartOverlay = std::chrono::steady_clock::now();
    static std::chrono::steady_clock::time_point endRenderOverlay   = std::chrono::steady_clock::now();

    static auto                                  PDEBUGOVERLAY       = CConfigValue<Config::BOOL>("debug:overlay");
    static auto                                  PDAMAGETRACKINGMODE = CConfigValue<Config::INTEGER>("debug:damage_tracking");
    static auto                                  PDAMAGEBLINK        = CConfigValue<Config::BOOL>("debug:damage_blink");
    static auto                                  PSOLDAMAGE          = CConfigValue<Config::BOOL>("debug:render_solitary_wo_damage");
    static auto                                  PVFR                = CConfigValue<Config::BOOL>("debug:vfr");
    static auto                                  POVER               = CConfigValue<Config::INTEGER>("render:use_overlay_plane");

    static int                                   damageBlinkCleanup = 0; // because double-buffered

    if (pMonitor->m_pixelSize.x < 1 || pMonitor->m_pixelSize.y < 1) {
        LOG(Log::ERR, "Refusing to render a monitor because of an invalid pixel size: {}", pMonitor->m_pixelSize);
        return;
    }

    if (!*PDAMAGEBLINK)
        damageBlinkCleanup = 0;

    if (*PDEBUGOVERLAY == 1)
        renderStart = std::chrono::steady_clock::now();

    if (!Core::compositor()->m_sessionActive)
        return;

    Event::bus()->m_events.render.preChecks.emit(pMonitor);

    if (Animation::mgr())
        Animation::mgr()->frameTick();

    {
        static bool once = true;
        if (once) {
            Event::bus()->m_events.start.emit();
            once = false;
        }
    }

    if (pMonitor->m_scheduledRecalc) {
        pMonitor->m_scheduledRecalc = false;
        if (pMonitor->m_activeWorkspace) // might be missing (mirror)
            pMonitor->m_activeWorkspace->space()->recalculate(Layout::RECALCULATE_REASON_RENDER_MONITOR);
    }

    const auto TRANSACTION = WP<Monitor::CMonitorWindowTransaction>(pMonitor->m_windowTransaction);
    if (TRANSACTION)
        TRANSACTION->onPreRender();
    const CScopeGuard transactionGuard([TRANSACTION] {
        if (TRANSACTION)
            TRANSACTION->onPostRender();
    });

    // needsFrame can be cleared by commits that didnt consume our damage like a
    // commit while a pageflip was in flight, so pending damage must keep the frame alive.
    if (!pMonitor->m_output->needsFrame && pMonitor->m_forceFullFrames == 0 && !pMonitor->m_damage.hasChanged() && !pMonitor->m_overlayDamage.hasChanged())
        return;

    if (!pMonitor->m_commitCoordinator->canBeginFrame()) {
        pMonitor->m_pendingFrame = true;
        return;
    }

    if (*PDEBUGOVERLAY == 1)
        Debug::overlay()->frameData(pMonitor);

    // tearing and DS first
    bool       shouldTear              = pMonitor->updateTearing();
    const bool canAttemptDirectScanout = pMonitor->canAttemptDirectScanoutFast();
    const auto presentationMode =
        shouldTear ? Aquamarine::eOutputPresentationMode::AQ_OUTPUT_PRESENTATION_IMMEDIATE : Aquamarine::eOutputPresentationMode::AQ_OUTPUT_PRESENTATION_VSYNC;
    if (pMonitor->m_output->state->state().presentationMode != presentationMode)
        pMonitor->m_output->state->setPresentationMode(presentationMode);

    const auto NOW = Time::steadyNow();
    CRegion    damage, finalDamage;

    bool       usingOverlay = shouldUseOverlay(pMonitor, pMonitor->m_activeWorkspace);

    // read after frameTick(), which can change the zoom
    const float ZOOMFACTOR = pMonitor->m_cursorZoom->value();

    auto&       zoomLocked = pMonitor->m_zoomController.m_softwareCursorLocked;
    if (zoomLocked && ZOOMFACTOR == 1.f) {
        Pointer::mgr()->unlockSoftwareForMonitor(pMonitor);
        zoomLocked = false;
    } else if (!zoomLocked && ZOOMFACTOR != 1.f) {
        Pointer::mgr()->lockSoftwareForMonitor(pMonitor);
        zoomLocked = true;
    }

    SRenderOptions renderOptions;
    renderOptions.mouseZoomFactor = Monitor::CMonitorZoomController::zoomFactor(ZOOMFACTOR, pMonitor->m_zoomAnimProgress->value(),
                                                                                pMonitor == State::monitorState()->query().vec(Pointer::mgr()->untransformedPosition()).run());

    if (pMonitor->m_zoomAnimProgress->value() != 1) {
        renderOptions.mouseZoomUseMouse  = false;
        renderOptions.useNearestNeighbor = false;
    }

    // has to go through the damage ring, otherwise older buffers will keep the previous zoom
    if (pMonitor->m_zoomController.shouldDamageEntire(renderOptions.mouseZoomFactor)) {
        pMonitor->m_damage.damageEntire();
        if (*POVER)
            pMonitor->m_overlayDamage.damageEntire();
    }

    bool overlayPassDone = false;
    if (canAttemptDirectScanout) {
        handleFullscreenSettings(pMonitor);
        if (usingOverlay && renderOverlayPass(pMonitor, NOW, renderOptions))
            overlayPassDone = true;
        if (pMonitor->attemptDirectScanout()) {
            if (!overlayPassDone && *POVER)
                pMonitor->m_overlayDamage.rotate();
            return;
        } else if (!pMonitor->m_lastScanout.expired() || pMonitor->m_directScanoutIsActive)
            pMonitor->handleDSleave();
    }

    Event::bus()->m_events.render.pre.emit(pMonitor);

    if (!shouldRenderMonitor(pMonitor) && damageBlinkCleanup == 0)
        return;

    if (*PDAMAGETRACKINGMODE == -1) {
        LOG(Log::CRIT, "Damage tracking mode -1 ????");
        return;
    }

    Event::bus()->m_events.render.stage.emit({RENDER_PRE, pMonitor, std::nullopt});

    pMonitor->m_renderingActive = true;
    CScopeGuard renderingGuard([pMonitor] { pMonitor->m_renderingActive = false; });

    // Most frames have no fading-out windows or layers for this monitor.
    if (!Desktop::fadingOutState()->fadeouts().empty())
        Desktop::fadingOutState()->cleanupForMonitor(pMonitor);

    // TODO: this is getting called with extents being 0,0,0,0 should it be?
    // potentially can save on resources.

    TRACY_GPU_ZONE("Render");

    std::optional<Monitor::CDamageRing::CTransaction> damageTransaction;
    if (!beginRender(pMonitor, damage, RENDER_MODE_NORMAL, {}, nullptr, false, renderOptions, &damageTransaction)) {
        LOG(Log::ERR, "renderer: couldn't beginRender()!");
        return;
    }
    bool              finishing = false;
    const CScopeGuard cleanup([&] {
        if (!finishing)
            abortRender();
    });

    // if we have no tracking or full tracking, invalidate the entire monitor
    if (*PDAMAGETRACKINGMODE == DAMAGE_TRACKING_NONE || *PDAMAGETRACKINGMODE == DAMAGE_TRACKING_MONITOR || pMonitor->m_forceFullFrames > 0 || damageBlinkCleanup > 0)
        damage = {0, 0, sc<int>(pMonitor->m_transformedSize.x) * 10, sc<int>(pMonitor->m_transformedSize.y) * 10};

    finalDamage = damage;

    auto& ctx = m_context;
    // update damage in renderdata as we modified it
    setDamage(ctx, damage, finalDamage);

    if (pMonitor->m_forceFullFrames > 0) {
        pMonitor->m_forceFullFrames -= 1;
        if (pMonitor->m_forceFullFrames > 10)
            pMonitor->m_forceFullFrames = 0;
    }

    Event::bus()->m_events.render.stage.emit({RENDER_BEGIN, pMonitor, ctx});

    bool renderCursor = true;

    if (pMonitor->m_solitaryClient && (!finalDamage.empty() || *PSOLDAMAGE))
        renderWindow(ctx, pMonitor->m_solitaryClient.lock(), pMonitor, pMonitor->m_solitaryClient->presentation().renderPresentation(), NOW, false,
                     RENDER_PASS_MAIN /* solitary = no popups */);
    else if (!finalDamage.empty()) {
        const bool    IS_MIRROR = pMonitor->isMirror();
        CMonitorScene scene(pMonitor, usingOverlay ? RL_PRIMARY : RL_ALL);
        scene.draw(ctx, NOW);

        if (IS_MIRROR)
            renderCursor = false;
        else {
            if (pMonitor == Desktop::focusState()->monitor()) {
                Notification::overlay()->draw(ctx, pMonitor);
                ErrorOverlay::overlay()->draw(ctx);
            }

            // for drawing the debug overlay
            if (!State::monitorState()->monitors().empty() && pMonitor == State::monitorState()->monitors().front() && *PDEBUGOVERLAY == 1) {
                renderStartOverlay = std::chrono::steady_clock::now();
                Debug::overlay()->draw(ctx);
                endRenderOverlay = std::chrono::steady_clock::now();
            }

            if (*PDAMAGEBLINK && damageBlinkCleanup == 0) {
                CRectPassElement::SRectData data;
                data.box   = {0, 0, pMonitor->m_transformedSize.x, pMonitor->m_transformedSize.y};
                data.color = CHyprColor(1.0, 0.0, 1.0, 100.0 / 255.0);
                ctx.m_pass.add(makeUnique<CRectPassElement>(data));
                damageBlinkCleanup = 1;
            } else if (*PDAMAGEBLINK) {
                damageBlinkCleanup++;
                if (damageBlinkCleanup > 3)
                    damageBlinkCleanup = 0;
            }
        }
    } else if (!pMonitor->isMirror()) {
        if (pMonitor->m_activeWorkspace)
            sendFrameEventsToWorkspace(pMonitor, pMonitor->m_activeWorkspace, NOW);
        if (pMonitor->m_activeSpecialWorkspace)
            sendFrameEventsToWorkspace(pMonitor, pMonitor->m_activeSpecialWorkspace, NOW);
    }

    renderCursor = renderCursor && shouldRenderCursor();

    if (renderCursor) {
        TRACY_GPU_ZONE("RenderCursor");
        Pointer::mgr()->renderSoftwareCursorsFor(ctx, pMonitor->m_self.lock(), NOW, ctx.m_data.damage);
    }

    if (pMonitor->m_dpmsBlackOpacity->value() != 0.F) {
        // render the DPMS black if we are animating
        CRectPassElement::SRectData data;
        data.box   = {0, 0, pMonitor->m_transformedSize.x, pMonitor->m_transformedSize.y};
        data.color = Colors::BLACK.modifyA(pMonitor->m_dpmsBlackOpacity->value());
        ctx.m_pass.add(makeUnique<CRectPassElement>(data));
    }

    Event::bus()->m_events.render.stage.emit({RENDER_LAST_MOMENT, pMonitor, ctx});

    finishing               = true;
    const auto renderResult = endRender();

    TRACY_GPU_COLLECT;

    if (usingOverlay) {
        if (!overlayPassDone)
            renderOverlayPass(pMonitor, NOW, renderOptions);
    } else {
        const auto& plane = pMonitor->m_output->getOverlayPlane();
        if (plane.has_value()) {
            pMonitor->m_output->state->setPlaneEnabled(plane->index, false);
        }
        if (*POVER)
            pMonitor->m_overlayDamage.rotate();
    }

    CRegion    frameDamage{renderResult.finalDamage};

    const auto TRANSFORM = Math::invertTransform(pMonitor->m_transform);
    frameDamage.transform(Math::wlTransformToHyprutils(TRANSFORM), pMonitor->m_transformedSize.x, pMonitor->m_transformedSize.y);

    if (*PDAMAGETRACKINGMODE == DAMAGE_TRACKING_NONE || *PDAMAGETRACKINGMODE == DAMAGE_TRACKING_MONITOR)
        frameDamage.add(0, 0, sc<int>(pMonitor->m_transformedSize.x), sc<int>(pMonitor->m_transformedSize.y));

    if (*PDAMAGEBLINK)
        frameDamage.add(damage);

    Event::bus()->m_events.render.stage.emit({RENDER_POST, pMonitor, std::nullopt});

    pMonitor->m_output->state->addDamage(frameDamage);
    bool submitted = true;
    if (commit)
        submitted = commitPendingAndDoExplicitSync(pMonitor, std::move(damageTransaction), renderResult.finalDamage);
    else {
        if (damageTransaction)
            damageTransaction->commit();
        pMonitor->m_commitCoordinator->stageRenderedDamage(renderResult.finalDamage, pMonitor->needsACopyFB());
    }

    if (shouldTear && submitted)
        pMonitor->m_tearingState.busy = true;

    if (*PDAMAGEBLINK || *PVFR == 0 || pMonitor->m_pendingFrame)
        pMonitor->scheduleFrame(Aquamarine::IOutput::AQ_SCHEDULE_RENDER_MONITOR);

    pMonitor->m_pendingFrame = false;

    if (*PDEBUGOVERLAY == 1) {
        const float durationUs = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - renderStart).count() / 1000.f;
        Debug::overlay()->renderData(pMonitor, durationUs);

        if (pMonitor == State::monitorState()->monitors().front()) {
            const float noOverlayUs = durationUs - std::chrono::duration_cast<std::chrono::nanoseconds>(endRenderOverlay - renderStartOverlay).count() / 1000.f;
            Debug::overlay()->renderDataNoOverlay(pMonitor, noOverlayUs);
        } else
            Debug::overlay()->renderDataNoOverlay(pMonitor, durationUs);
    }
}

static const hdr_output_metadata NO_HDR_METADATA = {.hdmi_metadata_type1 = hdr_metadata_infoframe{.eotf = 0}};

static hdr_output_metadata       createHDRMetadata(SImageDescription settings, PHLMONITOR monitor) {
    uint8_t eotf = 0;
    switch (settings.transferFunction) {
        case CM_TRANSFER_FUNCTION_GAMMA22:
        case CM_TRANSFER_FUNCTION_SRGB: eotf = 0; break; // used to send primaries and luminances to AQ. ignored for now
        case CM_TRANSFER_FUNCTION_ST2084_PQ: eotf = 2; break;
        case CM_TRANSFER_FUNCTION_EXT_LINEAR:
            eotf = 2;
            break; // should be Windows scRGB
        // case CM_TRANSFER_FUNCTION_HLG: eotf = 3; break; TODO check display capabilities first
        default: return NO_HDR_METADATA; // empty metadata for SDR
    }

    const auto toNits  = [](uint32_t value) { return sc<uint16_t>(std::min<uint32_t>(value, UINT16_MAX)); };
    const auto to16Bit = [](float value) { return sc<uint16_t>(std::round(std::clamp(value, 0.F, 1.F) * 50000)); };

    auto       colorimetry = settings.masteringPrimaries != SPCPRimaries{} ? settings.masteringPrimaries : settings.getPrimaries();
    auto       luminances  = settings.masteringLuminances.max > 0 ? settings.masteringLuminances :
                                                                    (settings.luminances != SImageDescription::SPCLuminances{} ?
                                                                         SImageDescription::SPCMasteringLuminances{.min = settings.luminances.min, .max = settings.luminances.max} :
                                                                         SImageDescription::SPCMasteringLuminances{.min = monitor->minLuminance(), .max = monitor->maxLuminance(10000)});

    LOG(Log::TRACE, "ColorManagement primaries {},{} {},{} {},{} {},{}", colorimetry.red.x, colorimetry.red.y, colorimetry.green.x, colorimetry.green.y, colorimetry.blue.x,
        colorimetry.blue.y, colorimetry.white.x, colorimetry.white.y);
    LOG(Log::TRACE, "ColorManagement min {}, max {}, cll {}, fall {}", luminances.min, luminances.max, settings.maxCLL, settings.maxFALL);
    return hdr_output_metadata{
        .metadata_type = 0,
        .hdmi_metadata_type1 =
            hdr_metadata_infoframe{
                .eotf          = eotf,
                .metadata_type = 0,
                .display_primaries =
                    {
                        {.x = to16Bit(colorimetry.red.x), .y = to16Bit(colorimetry.red.y)},
                        {.x = to16Bit(colorimetry.green.x), .y = to16Bit(colorimetry.green.y)},
                        {.x = to16Bit(colorimetry.blue.x), .y = to16Bit(colorimetry.blue.y)},
                    },
                .white_point                     = {.x = to16Bit(colorimetry.white.x), .y = to16Bit(colorimetry.white.y)},
                .max_display_mastering_luminance = toNits(luminances.max),
                .min_display_mastering_luminance = toNits(luminances.min * 10000),
                .max_cll                         = toNits(settings.maxCLL > 0 ? settings.maxCLL : monitor->maxCLL()),
                .max_fall                        = toNits(settings.maxFALL > 0 ? settings.maxFALL : monitor->maxFALL()),
            },
    };
}

static bool hdrMetadataEqual(const hdr_output_metadata& a, const hdr_output_metadata& b) {
    if (a.metadata_type != b.metadata_type)
        return false;

    static_assert(std::has_unique_object_representations_v<hdr_metadata_infoframe>);
    return std::memcmp(&a.hdmi_metadata_type1, &b.hdmi_metadata_type1, sizeof(a.hdmi_metadata_type1)) == 0;
}

static void applySurfaceHDRMetadata(SP<CWLSurfaceResource> surf, PHLMONITOR pMonitor, bool force) {
    const auto& CM = surf->m_colorManagement;

    if (CM->needsHdrMetadataUpdate()) {
        LOG(Log::INFO, "[CM] Recreating HDR metadata for surface");
        CM->setHDRMetadata(createHDRMetadata(CM->imageDescription(), pMonitor));
        force = true;
    }

    // changing blob causes a modeset, so try and skip it in cases where surface metadata is already applied
    if (force && !hdrMetadataEqual(CM->hdrMetadata(), pMonitor->m_output->state->state().hdrMetadata)) {
        LOG(Log::INFO, "[CM] Updating HDR metadata from surface");
        pMonitor->m_output->state->setHDRMetadata(CM->hdrMetadata());
    }
}

static void applyAutoHDR(PHLMONITOR pMonitor, bool wantHDR, bool configuredHDR) {
    static auto PAUTOHDR = CConfigValue<Config::INTEGER>("render:cm_auto_hdr");

    const auto  DESC_TF     = pMonitor->m_imageDescription->value().transferFunction;
    const bool  DESC_IS_HDR = DESC_TF == CM_TRANSFER_FUNCTION_ST2084_PQ || DESC_TF == CM_TRANSFER_FUNCTION_EXT_LINEAR;
    if (!*PAUTOHDR || DESC_IS_HDR == wantHDR || (DESC_IS_HDR && configuredHDR))
        return;

    const auto targetCM = wantHDR ? pMonitor->getAutoHDRType() : pMonitor->m_cmType;
    LOG(Log::INFO, "[CM] Auto HDR: changing monitor cm to {}", sc<uint8_t>(targetCM));
    pMonitor->applyCMType(targetCM, pMonitor->m_sdrEotf);
    pMonitor->m_previousFSWindow.reset(); // trigger CTM update
}

void IHyprRenderer::handleFullscreenSettings(PHLMONITOR pMonitor) {
    static auto PCT        = CConfigValue<Config::BOOL>("render:send_content_type");
    static auto PAUTOHDR   = CConfigValue<Config::INTEGER>("render:cm_auto_hdr");
    static auto PNONSHADER = CConfigValue<Config::INTEGER>("render:non_shader_cm");
    static auto PNSINTEROP = CConfigValue<Config::INTEGER>("render:non_shader_cm_interop");

    const bool  configuredHDR = (pMonitor->m_cmType == NCMType::CM_HDR_EDID || pMonitor->m_cmType == NCMType::CM_HDR);
    const bool  canAutoHDR    = *PAUTOHDR && pMonitor->m_activeMonitorRule.m_iccFile.empty();
    bool        wantHDR       = configuredHDR;

    // use primary WS when current WS is routed to overlay plane
    const auto FULLSCREEN_WORKSPACE = shouldUseOverlay(pMonitor, pMonitor->m_activeWorkspace) ? pMonitor->m_activeWorkspace : pMonitor->getCurrentWorkspace();
    const auto FULLSCREEN_WINDOW    = Fullscreen::controller()->getPresentedFullscreenModes(FULLSCREEN_WORKSPACE).internal == Fullscreen::FSMODE_FULLSCREEN ?
        Fullscreen::controller()->getPresentedFullscreenWindow(FULLSCREEN_WORKSPACE) :
        nullptr;

    if (pMonitor->supportsHDR()) {
        // HDR metadata determined by
        // HDR scRGB - monitor settings
        // HDR PQ surface & DS is active - surface settings

        bool       hdrIsHandled         = false;
        const auto ROOT_SURF            = FULLSCREEN_WINDOW ? FULLSCREEN_WINDOW->wlSurface()->resource() : nullptr;
        const auto SURF                 = ROOT_SURF ? ROOT_SURF->findWithCM() : nullptr;
        const bool SURF_HAS_CM          = SURF && SURF->m_colorManagement.valid() && SURF->m_colorManagement->hasImageDescription();
        const bool SURF_HDR_PASSTHROUGH = SURF_HAS_CM && SURF->m_colorManagement->isHDR() && SURF->m_colorManagement->isScanoutable();

        if (FULLSCREEN_WINDOW) {
            // we have a surface with image description
            if (SURF_HAS_CM) {
                const bool surfaceIsHDR = SURF->m_colorManagement->isHDR();
                wantHDR                 = configuredHDR || (canAutoHDR && surfaceIsHDR);
                if (FULLSCREEN_WINDOW && FULLSCREEN_WINDOW->m_ruleApplicator->noAutoHDR().valueOrDefault())
                    wantHDR = configuredHDR;
                if (SURF_HDR_PASSTHROUGH && !pMonitor->m_lastScanout.expired()) {
                    // DS HDR
                    // switch the monitor description now, otherwise the first composited frame after DS is rendered as sdr
                    applyAutoHDR(pMonitor, wantHDR, configuredHDR);
                    applySurfaceHDRMetadata(SURF, pMonitor, pMonitor->m_previousFSWindow != FULLSCREEN_WINDOW || pMonitor->m_needsHDRupdate);
                    pMonitor->m_hdrMetadataFromSurface = true;
                    pMonitor->m_hdrMetadataWindow      = FULLSCREEN_WINDOW;
                    hdrIsHandled                       = true;
                    pMonitor->m_needsHDRupdate         = false;
                }
            }
        }

        if (!hdrIsHandled) {
            const bool HDR_CHANGED = pMonitor->inHDR() != wantHDR;

            applyAutoHDR(pMonitor, wantHDR, configuredHDR);

            const bool KEEP_SURFACE_METADATA = pMonitor->m_hdrMetadataFromSurface && wantHDR && pMonitor->inHDR() && FULLSCREEN_WINDOW &&
                pMonitor->m_hdrMetadataWindow == FULLSCREEN_WINDOW && SURF_HDR_PASSTHROUGH;

            // keep surface metadata across DS drop-outs, but follow the surface if its image description changes meanwhile
            if (KEEP_SURFACE_METADATA)
                applySurfaceHDRMetadata(SURF, pMonitor, false);
            else {
                const auto WANTED  = wantHDR ? createHDRMetadata(pMonitor->m_imageDescription->value(), pMonitor) : NO_HDR_METADATA;
                const auto CURRENT = pMonitor->m_output->state->state().hdrMetadata;

                // Required in order to clear stale HDR metadata
                const bool INITIAL_SDR          = !pMonitor->m_needsHDRupdate && !wantHDR;
                const bool HDR_METADATA_CHANGED = wantHDR && !hdrMetadataEqual(WANTED, CURRENT);

                if (HDR_CHANGED || INITIAL_SDR || pMonitor->m_hdrMetadataFromSurface || HDR_METADATA_CHANGED) {
                    LOG(Log::INFO, wantHDR ? "[CM] Updating HDR metadata from monitor" : "[CM] Restoring SDR mode");
                    pMonitor->m_output->state->setHDRMetadata(WANTED);
                    pMonitor->m_hdrMetadataFromSurface = false;
                    pMonitor->m_hdrMetadataWindow.reset();
                }
            }

            pMonitor->m_needsHDRupdate = true;
        }
    } else if (pMonitor->inHDR()) {
        LOG(Log::INFO, "[CM] HDR isn't supported anymore, restoring SDR mode");
        pMonitor->m_output->state->setHDRMetadata(NO_HDR_METADATA);
        pMonitor->m_hdrMetadataFromSurface = false;
        pMonitor->m_hdrMetadataWindow.reset();
    }

    const bool needsWCG = pMonitor->wantsWideColor();
    if (pMonitor->m_output->state->state().wideColorGamut != needsWCG) {
        LOG(Log::TRACE, "Setting wide color gamut {}", needsWCG ? "on" : "off");
        pMonitor->m_output->state->setWideColorGamut(needsWCG);

        // FIXME do not trust enabled10bit, auto switch to 10bit and back if needed
        if (needsWCG && !pMonitor->m_enabled10bit) {
            LOG(Log::WARN, "Wide color gamut is enabled but the display is not in 10bit mode");
            static bool shown = false;
            if (!shown) {
                Notification::overlay()->addNotification(I18n::i18nEngine()->localize(I18n::TXT_KEY_NOTIF_WIDE_COLOR_NOT_10B, {{"name", pMonitor->m_name}}), CHyprColor{}, 15000,
                                                         ICON_WARNING);
                shown = true;
            }
        }
    }

    if (*PCT)
        pMonitor->m_output->state->setContentType(NContentType::toDRM(FULLSCREEN_WINDOW ? FULLSCREEN_WINDOW->getContentType() : CONTENT_TYPE_NONE));

    const auto FS_DESC    = FULLSCREEN_WINDOW ? pMonitor->getFSImageDescription() : std::nullopt;
    const auto FS_DESC_ID = FS_DESC.has_value() ? FS_DESC.value()->id() : 0;

    if (FULLSCREEN_WINDOW != pMonitor->m_previousFSWindow || FS_DESC_ID != pMonitor->m_previousFSDescId || (!FULLSCREEN_WINDOW && pMonitor->m_noShaderCTM) ||
        pMonitor->m_ctmUpdated) {
        const bool INTEROP  = (*PNSINTEROP == 1 || (*PNSINTEROP == 2 && FULLSCREEN_WINDOW && FULLSCREEN_WINDOW->getContentType() == CONTENT_TYPE_NONE));
        bool       resetCTM = !FULLSCREEN_WINDOW;
        if (FULLSCREEN_WINDOW) {
            if (*PNONSHADER == CM_NS_IGNORE)
                resetCTM = true;
            else if (pMonitor->needsCM() && pMonitor->canNoShaderCM(!pMonitor->m_lastScanout.expired()) && FS_DESC.has_value() &&
                     (*PNONSHADER != CM_NS_ONDEMAND || !pMonitor->m_lastScanout.expired())) {
                LOG(Log::INFO, "[CM] Updating fullscreen CTM");
                pMonitor->m_noShaderCTM = true;
                pMonitor->m_ctmUpdated  = false;
                auto conversion         = FS_DESC.value()->getPrimaries()->convertMatrix(pMonitor->m_imageDescription->getPrimaries());
                if (pMonitor->m_ctm != Mat3x3::identity() && INTEROP) {
                    const auto&                          ctm    = pMonitor->m_ctm.getMatrix();
                    std::array<std::array<double, 3>, 3> values = {
                        {
                            {ctm[0], ctm[1], ctm[2]},
                            {ctm[3], ctm[4], ctm[5]},
                            {ctm[6], ctm[7], ctm[8]},
                        },
                    };
                    conversion = conversion * Hyprgraphics::CMatrix3(values);
                }
                const auto mat = conversion.mat();
                // clang-format off
                const std::array<float, 9> CTM = {
                    mat[0][0], mat[0][1], mat[0][2], //
                    mat[1][0], mat[1][1], mat[1][2], //
                    mat[2][0], mat[2][1], mat[2][2], //
                };
                // clang-format on
                pMonitor->m_output->state->setCTM(CTM);
            } else if (!INTEROP && pMonitor->m_ctm != Mat3x3::identity()) {
                LOG(Log::INFO, "[CM] Setting identity CTM");
                pMonitor->m_noShaderCTM = true;
                pMonitor->m_ctmUpdated  = false;

                pMonitor->m_output->state->setCTM(Mat3x3::identity());
            } else
                resetCTM = true;
        }

        if (resetCTM && pMonitor->m_noShaderCTM) {
            LOG(Log::INFO, "[CM] No fullscreen CTM, restoring previous one");
            pMonitor->m_noShaderCTM = false;
            pMonitor->m_ctmUpdated  = true;
        }
    }

    if (pMonitor->m_ctmUpdated && !pMonitor->m_noShaderCTM) {
        pMonitor->m_ctmUpdated = false;
        pMonitor->m_output->state->setCTM(pMonitor->m_ctm);
    }

    // the fullscreen surface's preferred description depends on prefersHDRFor(), see getPreferredImageDescription()
    if (PROTO::colorManagement) {
        const auto AUTO_HDR_WINDOW = pMonitor->prefersHDRFor(FULLSCREEN_WINDOW) ? FULLSCREEN_WINDOW : nullptr;
        if (AUTO_HDR_WINDOW != pMonitor->m_autoHDRWindow) {
            pMonitor->m_autoHDRWindow = AUTO_HDR_WINDOW;
            PROTO::colorManagement->recheckFeedbacks();
        }
    }

    pMonitor->m_previousFSWindow = FULLSCREEN_WINDOW;
    pMonitor->m_previousFSDescId = FS_DESC_ID;
}

bool IHyprRenderer::commitPendingAndDoExplicitSync(PHLMONITOR pMonitor, std::optional<Monitor::CDamageRing::CTransaction> damage, const CRegion& renderedDamage) {
    handleFullscreenSettings(pMonitor);

    const auto                                staged = renderedDamage.empty() ? pMonitor->m_commitCoordinator->takeStagedRender() : std::nullopt;

    Monitor::COutputCommitCoordinator::SFrame frame{
        .kind              = Monitor::COutputCommitCoordinator::FRAME_COMPOSED,
        .damage            = std::move(damage),
        .renderedDamage    = staged ? staged->damage : renderedDamage,
        .rollbackSwapchain = true,
        .tearing           = pMonitor->m_output->state->state().presentationMode == Aquamarine::AQ_OUTPUT_PRESENTATION_IMMEDIATE,
        .vrr               = pMonitor->m_vrrActive,
        .copyFBPrepared    = staged ? staged->copyFBPrepared : pMonitor->needsACopyFB(),
    };

    const auto result = pMonitor->m_commitCoordinator->submit(std::move(frame));
    const bool ok     = result != Monitor::COutputCommitCoordinator::SUBMIT_FAILED;
    if (!ok)
        LOG(Log::TRACE, "Monitor state commit failed");

    return ok;
}

void IHyprRenderer::renderWorkspace(CRenderContext& ctx, PHLMONITOR pMonitor, PHLWORKSPACE pWorkspace, const Time::steady_tp& now, const CBox& geometry, eRenderLayers layers) {
    Vector2D translate = {geometry.x, geometry.y};
    float    scale     = sc<float>(geometry.width) / pMonitor->m_transformedSize.x;

    TRACY_GPU_ZONE("RenderWorkspace");

    if (!DELTALESSTHAN(sc<double>(geometry.width) / sc<double>(geometry.height), pMonitor->m_transformedSize.x / pMonitor->m_transformedSize.y, 0.01)) {
        LOG(Log::ERR, "Ignoring geometry in renderWorkspace: aspect ratio mismatch");
        scale     = 1.f;
        translate = Vector2D{};
    }

    renderAllClientsForWorkspace(ctx, pMonitor, pWorkspace, now, translate, scale, layers);
}

void IHyprRenderer::renderWorkspace(CRenderContext& ctx, PHLWORKSPACE workspace, const Time::steady_tp& now, eSceneMode mode) {
    if (mode == eSceneMode::MONITOR || !workspace)
        return;

    const auto MONITOR = workspace->m_monitor.lock();
    if (!MONITOR)
        return;

    // Selection only: use the owner's geometry without relayout or workspace activation.
    renderAllClientsForWorkspace(ctx, MONITOR, workspace, now, mode);
}

void IHyprRenderer::sendFrameEventsToWorkspace(PHLMONITOR pMonitor, PHLWORKSPACE pWorkspace, const Time::steady_tp& now) {
    for (const auto& view : Desktop::View::getViewsForWorkspace(pWorkspace)) {
        if (!view->mapped() || !view->acceptsInput() || !view->resource())
            continue;

        const auto alphaModifier = dynamicPointerCast<Desktop::View::IAlphaModifiable>(view);
        if (alphaModifier && !alphaModifier->alphaNonZero())
            continue;

        view->wlSurface()->resource()->frame(now);
    }
}

void IHyprRenderer::setSurfaceScanoutMode(SP<CWLSurfaceResource> surface, PHLMONITOR monitor) {
    if (!PROTO::linuxDma)
        return;

    PROTO::linuxDma->updateScanoutTranche(surface, monitor);
}

// taken from Sway.
// this is just too much of a spaghetti for me to understand
static void applyExclusive(CBox& usableArea, uint32_t anchor, int32_t exclusive, uint32_t exclusiveEdge, int32_t marginTop, int32_t marginRight, int32_t marginBottom,
                           int32_t marginLeft) {
    if (exclusive <= 0) {
        return;
    }
    struct {
        uint32_t singular_anchor;
        uint32_t anchor_triplet;
        double*  positive_axis;
        double*  negative_axis;
        int      margin;
    } edges[] = {
        // Top
        {
            .singular_anchor = ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP,
            .anchor_triplet  = ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT | ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP,
            .positive_axis   = &usableArea.y,
            .negative_axis   = &usableArea.height,
            .margin          = marginTop,
        },
        // Bottom
        {
            .singular_anchor = ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM,
            .anchor_triplet  = ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM,
            .positive_axis   = nullptr,
            .negative_axis   = &usableArea.height,
            .margin          = marginBottom,
        },
        // Left
        {
            .singular_anchor = ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT,
            .anchor_triplet  = ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM,
            .positive_axis   = &usableArea.x,
            .negative_axis   = &usableArea.width,
            .margin          = marginLeft,
        },
        // Right
        {
            .singular_anchor = ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT,
            .anchor_triplet  = ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT | ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM,
            .positive_axis   = nullptr,
            .negative_axis   = &usableArea.width,
            .margin          = marginRight,
        },
    };
    for (size_t i = 0; i < sizeof(edges) / sizeof(edges[0]); ++i) {
        if ((exclusiveEdge == edges[i].singular_anchor || anchor == edges[i].singular_anchor || anchor == edges[i].anchor_triplet) && exclusive + edges[i].margin > 0) {
            if (edges[i].positive_axis) {
                *edges[i].positive_axis += exclusive + edges[i].margin;
            }
            if (edges[i].negative_axis) {
                *edges[i].negative_axis -= exclusive + edges[i].margin;
            }
            break;
        }
    }
}

void IHyprRenderer::arrangeLayerArray(PHLMONITOR pMonitor, const std::vector<PHLLSREF>& layerSurfaces, bool exclusiveZone, CBox* usableArea) {
    CBox full_area = {pMonitor->m_position.x, pMonitor->m_position.y, pMonitor->m_size.x, pMonitor->m_size.y};

    for (auto const& ls : layerSurfaces) {
        if (!ls || !ls->m_layerSurface || (ls->m_flags & LAYER_FLAG_DEAD))
            continue;

        const auto PLAYER = ls->m_layerSurface;
        const auto PSTATE = &PLAYER->m_current;
        if (exclusiveZone != (PSTATE->exclusive > 0))
            continue;

        CBox bounds;
        if (PSTATE->exclusive == -1)
            bounds = full_area;
        else
            bounds = *usableArea;

        const Vector2D OLDSIZE = {ls->m_geometry.width, ls->m_geometry.height};

        CBox           box = {{}, PSTATE->desiredSize};
        // Horizontal axis
        const uint32_t both_horiz = ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT;
        if (box.width == 0)
            box.x = bounds.x;
        else if ((PSTATE->anchor & both_horiz) == both_horiz)
            box.x = bounds.x + ((bounds.width / 2) - (box.width / 2));
        else if ((PSTATE->anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT))
            box.x = bounds.x;
        else if ((PSTATE->anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT))
            box.x = bounds.x + (bounds.width - box.width);
        else
            box.x = bounds.x + ((bounds.width / 2) - (box.width / 2));

        // Vertical axis
        const uint32_t both_vert = ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM;
        if (box.height == 0)
            box.y = bounds.y;
        else if ((PSTATE->anchor & both_vert) == both_vert)
            box.y = bounds.y + ((bounds.height / 2) - (box.height / 2));
        else if ((PSTATE->anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP))
            box.y = bounds.y;
        else if ((PSTATE->anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM))
            box.y = bounds.y + (bounds.height - box.height);
        else
            box.y = bounds.y + ((bounds.height / 2) - (box.height / 2));

        // Margin
        if (box.width == 0) {
            box.x += PSTATE->margin.left;
            box.width = bounds.width - (PSTATE->margin.left + PSTATE->margin.right);
        } else if ((PSTATE->anchor & both_horiz) == both_horiz)
            ; // don't apply margins
        else if ((PSTATE->anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT))
            box.x += PSTATE->margin.left;
        else if ((PSTATE->anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT))
            box.x -= PSTATE->margin.right;

        if (box.height == 0) {
            box.y += PSTATE->margin.top;
            box.height = bounds.height - (PSTATE->margin.top + PSTATE->margin.bottom);
        } else if ((PSTATE->anchor & both_vert) == both_vert)
            ; // don't apply margins
        else if ((PSTATE->anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP))
            box.y += PSTATE->margin.top;
        else if ((PSTATE->anchor & ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM))
            box.y -= PSTATE->margin.bottom;

        if (box.width <= 0 || box.height <= 0) {
            LOG(Log::ERR, "LayerSurface {:x} has a negative/zero w/h???", rc<uintptr_t>(ls.get()));
            continue;
        }

        box.round(); // fix rounding errors

        ls->m_geometry = box;

        applyExclusive(*usableArea, PSTATE->anchor, PSTATE->exclusive, PSTATE->exclusiveEdge, PSTATE->margin.top, PSTATE->margin.right, PSTATE->margin.bottom, PSTATE->margin.left);

        if (Vector2D{box.width, box.height} != OLDSIZE)
            ls->m_layerSurface->configure(box.size());

        ls->setBox(box);
    }
}

void IHyprRenderer::arrangeLayersForMonitor(const MONITORID& monitor) {
    const auto PMONITOR = State::monitorState()->query().id(monitor).run();

    if (!PMONITOR || PMONITOR->m_size.x <= 0 || PMONITOR->m_size.y <= 0)
        return;

    // Reset the reserved
    PMONITOR->m_reservedArea.resetType(Desktop::RESERVED_DYNAMIC_TYPE_LS);

    const CBox ORIGINAL_USABLE_AREA = PMONITOR->logicalBoxMinusReserved();
    CBox       usableArea           = ORIGINAL_USABLE_AREA;

    for (auto& la : PMONITOR->m_layerSurfaceLayers) {
        std::ranges::stable_sort(
            la, [](const PHLLSREF& a, const PHLLSREF& b) { return a->m_ruleApplicator->order().valueOrDefault() > b->m_ruleApplicator->order().valueOrDefault(); });
    }

    for (auto const& la : PMONITOR->m_layerSurfaceLayers)
        arrangeLayerArray(PMONITOR, la, true, &usableArea);

    for (auto const& la : PMONITOR->m_layerSurfaceLayers)
        arrangeLayerArray(PMONITOR, la, false, &usableArea);

    PMONITOR->m_reservedArea.addType(Desktop::RESERVED_DYNAMIC_TYPE_LS, Desktop::CReservedArea{ORIGINAL_USABLE_AREA, usableArea});

    // damage the monitor if can
    damageMonitor(PMONITOR);

    Layout::mgr()->invalidateMonitorGeometries(PMONITOR);
}

void IHyprRenderer::damageSurface(SP<CWLSurfaceResource> pSurface, double x, double y, double scale) {
    if (!pSurface)
        return; // wut?

    const auto WLSURF = Desktop::View::CWLSurface::fromResource(pSurface);
    if (!WLSURF) {
        LOG(Log::ERR, "BUG THIS: No CWLSurface for surface in damageSurface!!!");
        return;
    }

    const auto SURFACE_BOX = WLSURF->getSurfaceBoxGlobal();

    // hack: schedule frame events
    if (!pSurface->m_current.callbacks.empty() && SURFACE_BOX && !SURFACE_BOX->empty()) {
        for (auto const& m : State::monitorState()->monitors()) {
            if (!m->m_output)
                continue;

            if (SURFACE_BOX->overlaps(m->logicalBox()))
                m->scheduleFrame(Aquamarine::IOutput::AQ_SCHEDULE_NEEDS_FRAME);
        }
    }

    CRegion damageBox = WLSURF->computeDamage(SURFACE_BOX);
    if (damageBox.empty())
        return;

    if (scale != 1.0)
        damageBox.scale(scale);

    Vector2D position = {x, y};
    if (const auto SUBSURFACE = Desktop::View::CSubsurface::fromView(WLSURF->view())) {
        const auto PROJECTION = SUBSURFACE->renderScale();
        if (PROJECTION != Vector2D{1, 1}) {
            // Match the window-local offset and size used by CSurfacePassElement.
            position += SUBSURFACE->coordsRelativeToParent() * (PROJECTION - Vector2D{1, 1});
            damageBox.scale(PROJECTION);
            clipSurfaceDamage(damageBox, pSurface->m_current.size * PROJECTION);
        }
    }
    const auto EXTENTS = damageBox.getExtents().translate(position);

    for (auto const& m : State::monitorState()->monitors()) {
        if (!m->m_output)
            continue;
        if (!EXTENTS.overlaps(m->logicalBox()))
            continue;

        m->addDamage(surfaceDamageToPixels(damageBox, position - m->m_position, m->m_scale));
    }

    static auto PLOGDAMAGE = CConfigValue<Config::BOOL>("debug:log_damage");

    if (*PLOGDAMAGE)
        LOG(Log::DEBUG, "Damage: Surface (extents): xy: {}, {} wh: {}, {}", EXTENTS.x, EXTENTS.y, EXTENTS.w, EXTENTS.h);
}

void IHyprRenderer::damageWindow(PHLWINDOW pWindow, bool forceFull) {
    CBox       windowBox        = pWindow->getFullWindowBoundingBox();
    const auto PWINDOWWORKSPACE = pWindow->presentation().workspace();
    if (PWINDOWWORKSPACE && PWINDOWWORKSPACE->m_renderOffset->isBeingAnimated() && !(pWindow->m_state & WINDOW_STATE_PINNED))
        windowBox.translate(PWINDOWWORKSPACE->m_renderOffset->value());
    windowBox.translate(pWindow->presentation().floatingOffset());
    windowBox = pWindow->effects().transformBoxForDamage(windowBox);

    for (auto const& m : State::monitorState()->monitors()) {
        if (forceFull || shouldRenderWindow(pWindow, m)) { // only damage if window is rendered on monitor
            CBox fixedDamageBox = {windowBox.x - m->m_position.x, windowBox.y - m->m_position.y, windowBox.width, windowBox.height};
            fixedDamageBox.scale(m->m_scale).round();
            m->addDamage(fixedDamageBox);
        }
    }

    static auto PLOGDAMAGE = CConfigValue<Config::BOOL>("debug:log_damage");

    if (*PLOGDAMAGE)
        LOG(Log::DEBUG, "Damage: Window ({}): xy: {}, {} wh: {}, {}", pWindow->metadata().title(), windowBox.x, windowBox.y, windowBox.width, windowBox.height);
}

void IHyprRenderer::damageMonitor(PHLMONITOR pMonitor) {
    if (!pMonitor || pMonitor->isMirror())
        return;

    CBox damageBox = {0, 0, INT16_MAX, INT16_MAX};
    pMonitor->addDamage(damageBox);

    static auto PLOGDAMAGE = CConfigValue<Config::BOOL>("debug:log_damage");

    if (*PLOGDAMAGE)
        LOG(Log::DEBUG, "Damage: Monitor {}", pMonitor->m_name);
}

void IHyprRenderer::damageBox(const CBox& box, bool skipFrameSchedule) {
    for (auto const& m : State::monitorState()->monitors()) {
        if (m->isMirror())
            continue; // don't damage mirrors traditionally

        if (!skipFrameSchedule) {
            CBox damageBox = box.copy().translate(-m->m_position).scale(m->m_scale).round();
            m->addDamage(damageBox);
        }
    }

    static auto PLOGDAMAGE = CConfigValue<Config::BOOL>("debug:log_damage");

    if (*PLOGDAMAGE)
        LOG(Log::DEBUG, "Damage: Box: xy: {}, {} wh: {}, {}", box.x, box.y, box.w, box.h);
}

void IHyprRenderer::damageBox(const int& x, const int& y, const int& w, const int& h) {
    CBox box = {x, y, w, h};
    damageBox(box);
}

void IHyprRenderer::damageRegion(const CRegion& rg) {
    rg.forEachRect([this](const auto& RECT) { damageBox(RECT.x1, RECT.y1, RECT.x2 - RECT.x1, RECT.y2 - RECT.y1); });
}

void IHyprRenderer::damageMirrorsWith(PHLMONITOR pMonitor, const CRegion& pRegion) {
    for (auto const& mirror : pMonitor->m_mirrors) {
        const auto monitor = mirror.lock();
        if (!monitor)
            continue;

        // transform the damage here, so it won't get clipped by the monitor damage ring
        CRegion transformed{pRegion};

        // we want to transform to the same box as in CHyprOpenGLImpl::renderMirrored
        double scale  = std::min(monitor->m_transformedSize.x / pMonitor->m_transformedSize.x, monitor->m_transformedSize.y / pMonitor->m_transformedSize.y);
        CBox   monbox = {0, 0, pMonitor->m_transformedSize.x * scale, pMonitor->m_transformedSize.y * scale};
        monbox.x      = (monitor->m_transformedSize.x - monbox.w) / 2;
        monbox.y      = (monitor->m_transformedSize.y - monbox.h) / 2;

        transformed.scale(scale);
        transformed.translate(Vector2D(monbox.x, monbox.y));

        monitor->addDamage(transformed);
        monitor->scheduleFrame(Aquamarine::IOutput::AQ_SCHEDULE_DAMAGE);
    }
}

void IHyprRenderer::renderDragIcon(CRenderContext& ctx, PHLMONITOR pMonitor, const Time::steady_tp& time) {
    PROTO::data->renderDND(ctx, pMonitor, time);
}

void IHyprRenderer::setCursorSurface(SP<Desktop::View::CWLSurface> surf, int hotspotX, int hotspotY, bool force) {
    m_cursorHasSurface = surf && surf->resource();

    m_lastCursorData.name     = "";
    m_lastCursorData.surf     = surf;
    m_lastCursorData.hotspotX = hotspotX;
    m_lastCursorData.hotspotY = hotspotY;

    if (m_cursorHidden && !force)
        return;

    Pointer::Cursor::mgr()->setCursorSurface(surf, {hotspotX, hotspotY});
}

void IHyprRenderer::setCursorFromName(const std::string& name, bool force) {
    m_cursorHasSurface = true;

    if (name == m_lastCursorData.name && !force)
        return;

    m_lastCursorData.name = name;

    static auto getShapeOrDefault = [](std::string_view name) -> wpCursorShapeDeviceV1Shape {
        const auto it = std::ranges::find(CURSOR_SHAPE_NAMES, name);

        if (it == CURSOR_SHAPE_NAMES.end()) {
            // clang-format off
            static const auto overrites = std::unordered_map<std::string_view, wpCursorShapeDeviceV1Shape> {
              {"top_side",  WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_N_RESIZE},
              {"bottom_side",  WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_S_RESIZE},
              {"left_side",  WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_W_RESIZE},
              {"right_side",  WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_E_RESIZE},
              {"top_left_corner",  WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NW_RESIZE},
              {"bottom_left_corner",  WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_SW_RESIZE},
              {"top_right_corner",  WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NE_RESIZE},
              {"bottom_right_corner",  WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_SE_RESIZE},
            };
            // clang-format on

            if (overrites.contains(name))
                return overrites.at(name);

            return WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT;
        }

        return sc<wpCursorShapeDeviceV1Shape>(std::distance(CURSOR_SHAPE_NAMES.begin(), it));
    };

    const auto newShape = getShapeOrDefault(name);

    if (newShape != m_lastCursorData.shape) {
        m_lastCursorData.shapePrevious = m_lastCursorData.shape;
        m_lastCursorData.switchedTimer.reset();
    }

    m_lastCursorData.shape = newShape;

    m_lastCursorData.surf.reset();

    if (m_cursorHidden && !force)
        return;

    Pointer::Cursor::mgr()->setCursorFromName(name);
}

void IHyprRenderer::ensureCursorRenderingMode() {
    static auto PINVISIBLE     = CConfigValue<Config::BOOL>("cursor:invisible");
    static auto PCURSORTIMEOUT = CConfigValue<Config::FLOAT>("cursor:inactive_timeout");
    static auto PHIDEONTOUCH   = CConfigValue<Config::BOOL>("cursor:hide_on_touch");
    static auto PHIDEONTABLET  = CConfigValue<Config::BOOL>("cursor:hide_on_tablet");
    static auto PHIDEONKEY     = CConfigValue<Config::BOOL>("cursor:hide_on_key_press");

    if (*PCURSORTIMEOUT <= 0)
        m_cursorHiddenConditions.hiddenOnTimeout = false;
    if (*PHIDEONTOUCH == 0)
        m_cursorHiddenConditions.hiddenOnTouch = false;
    if (*PHIDEONTABLET == 0)
        m_cursorHiddenConditions.hiddenOnTablet = false;
    if (*PHIDEONKEY == 0)
        m_cursorHiddenConditions.hiddenOnKeyboard = false;

    if (*PCURSORTIMEOUT > 0)
        m_cursorHiddenConditions.hiddenOnTimeout = *PCURSORTIMEOUT < Input::mgr()->m_lastCursorMovement.getSeconds();

    m_cursorHiddenByCondition =
        m_cursorHiddenConditions.hiddenOnTimeout || m_cursorHiddenConditions.hiddenOnTouch || m_cursorHiddenConditions.hiddenOnTablet || m_cursorHiddenConditions.hiddenOnKeyboard;

    const bool HIDE = m_cursorHiddenByCondition || (*PINVISIBLE != 0) || PROTO::inputCapture->isCaptured();

    if (HIDE == m_cursorHidden)
        return;

    if (HIDE)
        LOG(Log::DEBUG, "Hiding the cursor (hl-mandated)");
    else
        LOG(Log::DEBUG, "Showing the cursor (hl-mandated)");

    for (auto const& m : State::monitorState()->monitors()) {
        if (!Pointer::mgr()->softwareLockedFor(m))
            continue;

        Pointer::mgr()->damageCursor(m, m->shouldSkipScheduleFrameOnMouseEvent());
    }

    setCursorHidden(HIDE);
}

void IHyprRenderer::setCursorHidden(bool hide) {

    if (hide == m_cursorHidden)
        return;

    m_cursorHidden = hide;

    if (hide) {
        Pointer::mgr()->resetCursorImage();
        return;
    }

    if (m_lastCursorData.surf.has_value())
        setCursorSurface(m_lastCursorData.surf.value(), m_lastCursorData.hotspotX, m_lastCursorData.hotspotY, true);
    else if (!m_lastCursorData.name.empty())
        setCursorFromName(m_lastCursorData.name, true);
    else
        setCursorFromName("left_ptr", true);
}

SP<ITexture> IHyprRenderer::screencopyDeniedTexture() const {
    return m_screencopyDeniedTexture;
}

uint IHyprRenderer::failedAssetsCount() const {
    return m_failedAssetsNo;
}

const IHyprRenderer::SCursorData& IHyprRenderer::lastCursorData() const {
    return m_lastCursorData;
}

void IHyprRenderer::forgetCursorSurface(const Desktop::View::CWLSurface* surf) {
    if (m_lastCursorData.surf && m_lastCursorData.surf->get() == surf)
        m_lastCursorData.surf.reset();
}

void IHyprRenderer::requestScreenShaderReload() {
    m_reloadScreenShader = true;
}

bool IHyprRenderer::consumeScreenShaderReload() {
    return std::exchange(m_reloadScreenShader, false);
}

bool IHyprRenderer::shouldRenderCursor() {
    return !m_cursorHidden && m_cursorHasSurface;
}

static int handleCrashLoop(void* data) {

    Notification::overlay()->addNotification(std::format("Hyprland will crash in {}s.", 10 - sc<int>(Render::renderer()->m_crashingDistort * 2.f)), CHyprColor(0), 5000, ICON_INFO);

    Render::renderer()->m_crashingDistort += 0.5f;

    if (Render::renderer()->m_crashingDistort >= 5.5f)
        raise(SIGABRT);

    wl_event_source_timer_update(Render::renderer()->m_crashingLoop, 1000);

    return 1;
}

void IHyprRenderer::initiateManualCrash() {
    Notification::overlay()->addNotification("Manual crash initiated. Farewell...", CHyprColor(0), 5000, ICON_INFO);

    m_crashingLoop = wl_event_loop_add_timer(Core::compositor()->m_wlEventLoop, handleCrashLoop, nullptr);
    wl_event_source_timer_update(m_crashingLoop, 1000);

    m_crashingInProgress = true;
    m_crashingDistort    = 0.5;

    m_globalTimer.reset();

    **rc<Config::INTEGER* const*>(Config::mgr()->getConfigValue("debug:damage_tracking").dataptr) = 0;
}

SP<IRenderbuffer> IHyprRenderer::getOrCreateRenderbuffer(SP<Aquamarine::IBuffer> buffer, uint32_t fmt) {
    auto it = std::ranges::find_if(m_renderbuffers, [&](const auto& other) { return other->m_hlBuffer == buffer; });

    if (it != m_renderbuffers.end())
        return *it;

    auto buf = getOrCreateRenderbufferInternal(buffer, fmt);

    if (!buf->good())
        return nullptr;

    m_renderbuffers.emplace_back(buf);
    return buf;
}

bool IHyprRenderer::beginFullFakeRender(PHLMONITOR pMonitor, CRegion& damage, SP<IFramebuffer> fb) {
    return beginRender(pMonitor, damage, RENDER_MODE_FULL_FAKE, nullptr, fb, true);
}

bool IHyprRenderer::beginRenderToBuffer(PHLMONITOR pMonitor, CRegion& damage, SP<IHLBuffer> buffer, bool simple) {
    return beginRender(pMonitor, damage, RENDER_MODE_TO_BUFFER, buffer, nullptr, simple);
}

void IHyprRenderer::onRenderbufferDestroy(IRenderbuffer* rb) {
    std::erase_if(m_renderbuffers, [&](const auto& rbo) { return rbo.get() == rb; });
}

bool IHyprRenderer::isNvidia() {
    return m_nvidia;
}

bool IHyprRenderer::isIntel() {
    return m_intel;
}

bool IHyprRenderer::isSoftware() {
    return m_software;
}

bool IHyprRenderer::isMgpu() {
    return m_mgpu;
}

void IHyprRenderer::addWindowToRenderUnfocused(PHLWINDOW window) {
    static auto PFPS = CConfigValue<Config::INTEGER>("misc:render_unfocused_fps");

    if (*PFPS <= 0)
        return;

    if (std::ranges::find(m_renderUnfocused, window) != m_renderUnfocused.end())
        return;

    m_renderUnfocused.emplace_back(window);

    if (!m_renderUnfocusedTimer->armed())
        m_renderUnfocusedTimer->updateTimeout(std::chrono::milliseconds(1000 / *PFPS));
}

static DRMFormat snapshotFormat(PHLMONITOR monitor) {
    return monitor->useFP16() ? DRM_FORMAT_ABGR16161616F : DRM_FORMAT_ABGR8888;
}

SP<IFramebuffer> IHyprRenderer::makeSnapshotFB(PHLWINDOW pWindow) {
    return makeSnapshotFB(pWindow, eSceneMode::MONITOR);
}

SP<IFramebuffer> IHyprRenderer::makeSnapshotFB(PHLWINDOW pWindow, eSceneMode mode) {
    if (m_context.active())
        return nullptr;

    const bool WORKSPACE = mode != eSceneMode::MONITOR;
    if (WORKSPACE && (!Screenshare::mgr() || !Screenshare::mgr()->needsWorkspaceCaptureSnapshot(pWindow)))
        return nullptr;

    // we trust the window is valid.
    const auto PMONITOR = pWindow->presentation().monitor();

    if (!PMONITOR || !PMONITOR->m_output || PMONITOR->m_pixelSize.x <= 0 || PMONITOR->m_pixelSize.y <= 0)
        return nullptr;

    if (!WORKSPACE && !shouldRenderWindow(pWindow))
        return nullptr; // ignore, window is not being rendered

    LOG(Log::DEBUG, "renderer: making a snapshot of {:x}", rc<uintptr_t>(pWindow.get()));

    // we need to "damage" the entire monitor
    // so that we render the entire window
    // this is temporary, doesn't mess with the actual damage
    CRegion    fakeDamage{0, 0, sc<int>(PMONITOR->m_transformedSize.x), sc<int>(PMONITOR->m_transformedSize.y)};

    const auto PFRAMEBUFFER = createFB(WORKSPACE ? "workspace window snapshot" : "window snapshot");

    if (!PFRAMEBUFFER->alloc(PMONITOR->m_transformedSize.x, PMONITOR->m_transformedSize.y, WORKSPACE ? DRM_FORMAT_ARGB8888 : snapshotFormat(PMONITOR)))
        return nullptr;
    PFRAMEBUFFER->setImageDescription(WORKSPACE ? DEFAULT_SRGB_IMAGE_DESCRIPTION : PMONITOR->workBufferImageDescription());

    SRenderOptions options;
    if (WORKSPACE)
        options.sceneResources = makeShared<CSceneResources>(createFB("workspace snapshot blur"),
                                                             SSceneBufferDescription{.format = DRM_FORMAT_ARGB8888, .imageDescription = DEFAULT_SRGB_IMAGE_DESCRIPTION});

    if (!beginRender(PMONITOR, fakeDamage, RENDER_MODE_FULL_FAKE, nullptr, PFRAMEBUFFER, true, options))
        return nullptr;
    bool              finishing = false;
    const CScopeGuard cleanup([&] {
        if (!finishing)
            abortRender();
    });

    m_context.m_renderingSnapshot    = true;
    m_context.m_renderingCapture     = WORKSPACE;
    m_context.m_blockSurfaceFeedback = WORKSPACE;

    draw(m_context, CClearPassElement::SClearData{CHyprColor(0, 0, 0, 0)});
    startRenderPass(m_context);

    LOG(Log::DEBUG, "renderer: cleared a snapshot of {:x}", rc<uintptr_t>(pWindow.get()));

    const auto PRESENTATION = resolveWindowSnapshotPresentation(pWindow->presentation().renderPresentation(mode));
    renderWindow(m_context, pWindow, PMONITOR, PRESENTATION, Time::steadyNow(), !pWindow->backend().traits().suggestsNoBorder, RENDER_PASS_ALL);

    LOG(Log::DEBUG, "renderer: rendered a snapshot of {:x}", rc<uintptr_t>(pWindow.get()));

    finishing = true;
    endRender();

    LOG(Log::DEBUG, "renderer: made a snapshot of {:x}", rc<uintptr_t>(pWindow.get()));

    return PFRAMEBUFFER;
}

SP<IFramebuffer> IHyprRenderer::makeSnapshotFB(PHLLS pLayer) {
    if (m_context.active())
        return nullptr;

    // we trust the window is valid.
    const auto PMONITOR = pLayer->m_monitor.lock();

    if (!PMONITOR || !PMONITOR->m_output || PMONITOR->m_pixelSize.x <= 0 || PMONITOR->m_pixelSize.y <= 0)
        return nullptr;

    LOG(Log::DEBUG, "renderer: making a snapshot of layer {:x}", rc<uintptr_t>(pLayer.get()));

    // we need to "damage" the entire monitor
    // so that we render the entire window
    // this is temporary, doesn't mess with the actual damage
    CRegion    fakeDamage{0, 0, sc<int>(PMONITOR->m_transformedSize.x), sc<int>(PMONITOR->m_transformedSize.y)};

    const auto PFRAMEBUFFER = createFB("layer snapshot");

    PFRAMEBUFFER->alloc(PMONITOR->m_transformedSize.x, PMONITOR->m_transformedSize.y, snapshotFormat(PMONITOR));
    PFRAMEBUFFER->setImageDescription(PMONITOR->workBufferImageDescription());

    if (!beginFullFakeRender(PMONITOR, fakeDamage, PFRAMEBUFFER))
        return nullptr;
    bool              finishing = false;
    const CScopeGuard cleanup([&] {
        if (!finishing)
            abortRender();
    });

    m_context.m_renderingSnapshot = true;

    draw(m_context, CClearPassElement::SClearData{CHyprColor(0, 0, 0, 0)});
    startRenderPass(m_context);

    LOG(Log::DEBUG, "renderer: cleared a snapshot of layer {:x}", rc<uintptr_t>(pLayer.get()));

    // draw the layer
    renderLayer(m_context, pLayer, PMONITOR, Time::steadyNow());

    LOG(Log::DEBUG, "renderer: rendered a snapshot of layer {:x}", rc<uintptr_t>(pLayer.get()));

    finishing = true;
    endRender();

    LOG(Log::DEBUG, "renderer: made a snapshot of layer {:x}", rc<uintptr_t>(pLayer.get()));

    return PFRAMEBUFFER;
}

SP<IFramebuffer> IHyprRenderer::makeSnapshotFB(WP<Desktop::View::CPopup> popup) {
    return makeSnapshotFB(popup, eSceneMode::MONITOR);
}

SP<IFramebuffer> IHyprRenderer::makeSnapshotFB(WP<Desktop::View::CPopup> popup, eSceneMode mode) {
    if (m_context.active())
        return nullptr;

    const bool WORKSPACE = mode != eSceneMode::MONITOR;
    const auto WINDOW    = popup->windowOwner();
    if (WORKSPACE && (!Screenshare::mgr() || !Screenshare::mgr()->needsWorkspaceCaptureSnapshot(WINDOW) || !shouldRenderPopup(popup, true)))
        return nullptr;

    // we trust the window is valid.
    const auto PMONITOR = WINDOW ? WINDOW->presentation().monitor() : popup->getMonitor();

    if (!PMONITOR || !PMONITOR->m_output || PMONITOR->m_pixelSize.x <= 0 || PMONITOR->m_pixelSize.y <= 0)
        return nullptr;

    if (!WORKSPACE && (!popup->mapped() || !popupInputAllowsRendering(popup) || !popup->alphaNonZero()))
        return nullptr;

    LOG(Log::DEBUG, "renderer: making a snapshot of {:x}", rc<uintptr_t>(popup.get()));

    CRegion    fakeDamage{0, 0, PMONITOR->m_transformedSize.x, PMONITOR->m_transformedSize.y};

    const auto PFRAMEBUFFER = createFB(WORKSPACE ? "workspace popup snapshot" : "popup shapshot");

    if (!PFRAMEBUFFER->alloc(PMONITOR->m_transformedSize.x, PMONITOR->m_transformedSize.y, WORKSPACE ? DRM_FORMAT_ARGB8888 : snapshotFormat(PMONITOR)))
        return nullptr;
    PFRAMEBUFFER->setImageDescription(WORKSPACE ? DEFAULT_SRGB_IMAGE_DESCRIPTION : PMONITOR->workBufferImageDescription());

    SRenderOptions options;
    if (WORKSPACE)
        options.sceneResources = makeShared<CSceneResources>(createFB("workspace snapshot blur"),
                                                             SSceneBufferDescription{.format = DRM_FORMAT_ARGB8888, .imageDescription = DEFAULT_SRGB_IMAGE_DESCRIPTION});

    if (!beginRender(PMONITOR, fakeDamage, RENDER_MODE_FULL_FAKE, nullptr, PFRAMEBUFFER, true, options))
        return nullptr;
    bool              finishing = false;
    const CScopeGuard cleanup([&] {
        if (!finishing)
            abortRender();
    });

    m_context.m_renderingSnapshot    = true;
    m_context.m_renderingCapture     = WORKSPACE;
    m_context.m_blockSurfaceFeedback = WORKSPACE;

    auto& ctx = m_context;
    draw(ctx, CClearPassElement::SClearData{CHyprColor(0, 0, 0, 0)});

    CSurfacePassElement::SRenderData renderdata;
    renderdata.pos             = popup->coordsGlobal();
    renderdata.alpha           = 1.F;
    renderdata.dontRound       = true; // don't round popups
    renderdata.pMonitor        = PMONITOR;
    renderdata.squishOversized = false; // don't squish popups
    renderdata.popup           = true;
    renderdata.blur            = false;

    if (WORKSPACE) {
        renderdata.workspacePresentation = WINDOW->presentation().renderPresentation(mode);
        // coordsGlobal() contains the raw window position, without workspace offsets.
        renderdata.pos += renderdata.workspacePresentation.floatingOffset - WINDOW->backend().geometry().box.pos();
        renderdata.alpha              = WINDOW->m_ruleApplicator->opaque().valueOrDefault() ? 1.F : renderdata.workspacePresentation.alpha;
        renderdata.fadeAlpha          = renderdata.workspacePresentation.fadeAlpha;
        renderdata.pWindow            = WINDOW;
        renderdata.useNearestNeighbor = WINDOW->m_ruleApplicator->nearestNeighbor().valueOrDefault();
    }

    pushSurfaceTree(ctx, popup->wlSurface()->resource(), renderdata, false);

    finishing = true;
    endRender();

    return PFRAMEBUFFER;
}

void IHyprRenderer::renderFadeouts(CRenderContext& ctx, PHLMONITOR monitor, Desktop::eFadeoutPlane plane, PHLWORKSPACE workspace) {
    renderFadeouts(ctx, monitor, plane, workspace, eSceneMode::MONITOR);
}

void IHyprRenderer::renderFadeouts(CRenderContext& ctx, PHLMONITOR monitor, Desktop::eFadeoutPlane plane, PHLWORKSPACE workspace, eSceneMode mode) {
    if (!monitor)
        return;

    if (mode != eSceneMode::MONITOR && !workspace)
        return;

    std::vector<SP<Desktop::IFadeout>> fadeouts;
    for (auto const& fadeout : Desktop::fadingOutState()->fadeouts()) {
        if (!fadeout || fadeout->monitor() != monitor)
            continue;

        const auto SOURCE = fadeout->source();
        if (!ctx.shouldRenderContent(SOURCE.noScreenShare))
            continue;

        if (sceneFadeoutPlane(mode, fadeout->plane(), SOURCE.pinned) != plane)
            continue;

        if (mode == eSceneMode::MONITOR) {
            if (fadeout->workspace() && fadeout->workspace() != workspace)
                continue;
        } else {
            if (!sceneSelectsFadeout(mode, SOURCE.type, SOURCE.workspace && SOURCE.workspace == workspace, SOURCE.pinned))
                continue;
        }

        fadeouts.emplace_back(fadeout);
    }

    std::ranges::sort(fadeouts, {}, [](const auto& fadeout) { return fadeout->zIndex(); });

    CRegion fakeDamage{0, 0, monitor->m_transformedSize.x, monitor->m_transformedSize.y};
    for (auto const& fadeout : fadeouts) {
        const auto FB = fadeout->framebuffer(mode);
        if (!FB || !FB->getTexture())
            continue;

        const auto EFFECTS = fadeout->effects();

        if (EFFECTS.dimAroundAlpha > 0.F) {
            CRectPassElement::SRectData data;
            data.box   = {0, 0, monitor->m_transformedSize.x, monitor->m_transformedSize.y};
            data.color = CHyprColor(0, 0, 0, EFFECTS.dimAroundAlpha);
            addPassElement(ctx, makeUnique<CRectPassElement>(data));
        }

        if (EFFECTS.preBlur) {
            CRectPassElement::SRectData data;
            data.box           = EFFECTS.preBlur->box;
            data.color         = CHyprColor(0, 0, 0, 0);
            data.blur          = true;
            data.blurA         = EFFECTS.preBlur->alpha;
            data.round         = EFFECTS.preBlur->round;
            data.roundingPower = EFFECTS.preBlur->roundingPower;
            data.xray          = EFFECTS.preBlur->xray;
            addPassElement(ctx, makeUnique<CRectPassElement>(data));
        }

        CTexPassElement::SRenderData data;
        data.tex                   = FB->getTexture();
        data.box                   = fadeout->renderBox();
        data.a                     = fadeout->alpha();
        data.damage                = fakeDamage;
        data.blur                  = EFFECTS.textureBlur.enabled;
        data.blurA                 = EFFECTS.textureBlur.alpha;
        data.forceBlurBlend        = EFFECTS.textureBlur.forceBlend;
        data.blurShapeInvalid      = true;
        data.ignoreAlpha           = EFFECTS.textureBlur.ignoreAlpha;
        data.blockBlurOptimization = EFFECTS.textureBlur.blockBlurOptimization;

        addPassElement(ctx, makeUnique<CTexPassElement>(std::move(data)));
    }
}

NColorManagement::PImageDescription IHyprRenderer::workBufferImageDescription(CRenderContext& ctx) {
    if (ctx.sceneResources() && ctx.sceneResources()->bufferDescription())
        return ctx.sceneResources()->bufferDescription()->imageDescription;

    if (!ctx.m_data.pMonitor)
        return LINEAR_IMAGE_DESCRIPTION;

    return ctx.m_data.pMonitor->workBufferImageDescription();
}

SP<ITexture> IHyprRenderer::renderSplash(const std::function<SP<ITexture>(const int, const int, unsigned char* const)>& handleData, const int fontSize, const int maxWidth,
                                         const int maxHeight) {
    static auto PSPLASHCOLOR = CConfigValue<Config::INTEGER>("misc:col.splash");
    static auto PSPLASHFONT  = CConfigValue<std::string>("misc:splash_font_family");
    static auto FALLBACKFONT = CConfigValue<std::string>("misc:font_family");

    const auto  FONTFAMILY = *PSPLASHFONT != STRVAL_EMPTY ? *PSPLASHFONT : *FALLBACKFONT;
    const auto  COLOR      = CHyprColor(*PSPLASHCOLOR);

    const auto  CAIROSURFACE = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, maxWidth, maxHeight);
    const auto  CAIRO        = cairo_create(CAIROSURFACE);

    cairo_set_antialias(CAIRO, CAIRO_ANTIALIAS_GOOD);
    cairo_save(CAIRO);
    cairo_set_source_rgba(CAIRO, 0, 0, 0, 0);
    cairo_set_operator(CAIRO, CAIRO_OPERATOR_SOURCE);
    cairo_paint(CAIRO);
    cairo_restore(CAIRO);

    PangoLayout*          layoutText = pango_cairo_create_layout(CAIRO);
    PangoFontDescription* pangoFD    = pango_font_description_new();

    pango_font_description_set_family_static(pangoFD, FONTFAMILY.c_str());
    pango_font_description_set_absolute_size(pangoFD, fontSize * PANGO_SCALE);
    pango_font_description_set_style(pangoFD, PANGO_STYLE_NORMAL);
    pango_font_description_set_weight(pangoFD, PANGO_WEIGHT_NORMAL);
    pango_layout_set_font_description(layoutText, pangoFD);

    cairo_set_source_rgba(CAIRO, COLOR.r, COLOR.g, COLOR.b, COLOR.a);
    int textW = 0, textH = 0;
    pango_layout_set_text(layoutText, Core::compositor()->m_currentSplash.c_str(), -1);
    pango_layout_get_size(layoutText, &textW, &textH);
    textW = std::ceil((float)textW / PANGO_SCALE + fontSize / 10.f);
    textH = std::ceil((float)textH / PANGO_SCALE + fontSize / 10.f);

    cairo_move_to(CAIRO, 0, 0);
    pango_cairo_show_layout(CAIRO, layoutText);

    pango_font_description_free(pangoFD);
    g_object_unref(layoutText);

    cairo_surface_flush(CAIROSURFACE);

    const auto smallSurf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, textW, textH);
    const auto small     = cairo_create(smallSurf);
    cairo_set_source_surface(small, CAIROSURFACE, 0, 0);
    cairo_rectangle(small, 0, 0, textW, textH);
    cairo_set_operator(small, CAIRO_OPERATOR_SOURCE);
    cairo_fill(small);
    cairo_surface_flush(smallSurf);

    auto tex = handleData(textW, textH, cairo_image_surface_get_data(smallSurf));

    cairo_surface_destroy(smallSurf);
    cairo_destroy(small);

    cairo_surface_destroy(CAIROSURFACE);
    cairo_destroy(CAIRO);
    return tex;
}

// color, target description, SDR min and max luminance, saturation, brightness
using ColorConversionKey = std::tuple<float, float, float, float, uint64_t, float, int, float, float>;

struct SColorConversionKeyHash {
    size_t operator()(const ColorConversionKey& key) const {
        size_t hash = 0;

        // fold each tuple element to a order sensitive hash the constant is
        // the 64-bit golden-ratio value used to
        // distribute bits and reduce collisions between adjacent fields.
        const auto hashCombine = [&hash](const auto& value) { hash ^= std::hash<std::decay_t<decltype(value)>>{}(value) + 0x9e3779b97f4a7c15ULL + (hash << 6) + (hash >> 2); };

        std::apply([&hashCombine](const auto&... values) { (hashCombine(values), ...); }, key);

        return hash;
    }
};

constexpr const size_t MAX_COLOR_CONVERSION_CACHE_SIZE = 4096;

static auto            colorConversionCache = []() {
    std::unordered_map<ColorConversionKey, CHyprColor, SColorConversionKeyHash> cache;
    cache.reserve(MAX_COLOR_CONVERSION_CACHE_SIZE);
    return cache;
}();

//
CHyprColor IHyprRenderer::getConvertedColor(CRenderContext& ctx, const CHyprColor& color) {
    const auto DESCR = ctx.m_data.currentFB ? ctx.m_data.currentFB->imageDescription() : workBufferImageDescription(ctx);

    if (!DESCR) {
        LOG(Log::ERR, "getConvertedColor: failed to get image description");
        return color;
    }

    if (colorConversionCache.size() >= MAX_COLOR_CONVERSION_CACHE_SIZE)
        colorConversionCache.clear();

    const auto               PMONITOR        = ctx.m_data.pMonitor;
    const float              SDRMINLUMINANCE = PMONITOR ? PMONITOR->m_sdrMinLuminance : -1.F;
    const int                SDRMAXLUMINANCE = PMONITOR ? PMONITOR->m_sdrMaxLuminance : -1;
    const ColorConversionKey key             = {
        color.r, color.g, color.b, color.a, DESCR->id(), SDRMINLUMINANCE, SDRMAXLUMINANCE, PMONITOR ? PMONITOR->m_sdrSaturation : 1.F, PMONITOR ? PMONITOR->m_sdrBrightness : 1.F,
    };

    if (const auto IT = colorConversionCache.find(key); IT != colorConversionCache.end())
        return IT->second;

    const auto settings  = getCMSettings(ctx, DEFAULT_SRGB_IMAGE_DESCRIPTION, DESCR, nullptr, true, SDRMINLUMINANCE, SDRMAXLUMINANCE);
    const auto converted = convertColor(color, DEFAULT_SRGB_IMAGE_DESCRIPTION, DESCR, settings);
    colorConversionCache.emplace(key, converted);

    return converted;
}
