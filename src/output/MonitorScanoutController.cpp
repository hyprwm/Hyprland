#include "MonitorScanoutController.hpp"
#include "Monitor.hpp"
#include "../event/EventBus.hpp"
#include "../desktop/view/window/WindowEffectsController.hpp"
#include "../desktop/view/window/WindowPresentation.hpp"
#include "../protocols/platform/surface/ColorManagement.hpp"
#include "../protocols/platform/shell/LayerShell.hpp"
#include "../protocols/platform/surface/PresentationTime.hpp"
#include "../pointer/PointerManager.hpp"
#include "../pointer/cursor/CursorVisibilityController.hpp"
#include "../protocols/platform/core/DataDevice.hpp"
#include "../screenshare/ScreenshareManager.hpp"
#include "../fullscreen/FullscreenController.hpp"
#include "../errorOverlay/Overlay.hpp"
#include "../state/MonitorState.hpp"
#include "../state/workspace/State.hpp"
#include "../desktop/state/FocusState.hpp"
#include "OutputCommitCoordinator.hpp"
#include "MonitorWindowTransaction.hpp"
#include <aquamarine/output/Output.hpp>
#include <aquamarine/backend/Backend.hpp>
#include "../notification/NotificationOverlay.hpp"
#include "../desktop/view/window/Window.hpp"
#include "MonitorColorController.hpp"
#include "MonitorZoomController.hpp"
#include "../config/ConfigValue.hpp"
#include "../debug/log/Logger.hpp"
#include "../render/Renderer.hpp"
#include "../desktop/view/LayerSurface.hpp"
#include "../desktop/state/FadingOutState.hpp"
#include "../desktop/state/WindowState.hpp"
#include "../sessionLock/SessionLockManager.hpp"
#include "../helpers/time/Time.hpp"
#include <hyprutils/memory/UniquePtr.hpp>
#include <hyprutils/string/String.hpp>
#include <hyprutils/utils/ScopeGuard.hpp>
#include <cstring>
#include <climits>
#include <optional>
#include <ranges>
#include <vector>
#include <algorithm>

using namespace Monitor;
using namespace NColorManagement;
using namespace Hyprutils::Utils;
using enum NContentType::eContentType;

CMonitorScanoutController::CMonitorScanoutController(CMonitor* monitor) : m_monitor(monitor) {
    m_windowClosedListener = Event::bus()->m_events.window.close.listen([this](PHLWINDOW window) {
        if (m_solitaryClient == window)
            m_solitaryClient.reset();
    });

    m_cursorMovedListener = Event::bus()->m_events.monitor.cursorMoved.listen([this](PHLMONITOR monitor) {
        if (monitor.get() == m_monitor)
            onCursorMoved();
    });

    m_hardwareCursorChangedListener = Event::bus()->m_events.monitor.hardwareCursorChanged.listen([this](PHLMONITOR monitor) {
        if (monitor.get() == m_monitor)
            m_scanoutNeedsCursorUpdate = true;
    });
}

void CMonitorScanoutController::onCursorMoved() {
    if (!m_tearingState.activelyTearing || !m_solitaryClient || !Pointer::Cursor::visibility()->shouldRender())
        return;

    // submit a frame immediately. This will only update the cursor pos.
    // output->state->setBuffer(output->state->state().buffer);
    // output->state->addDamage(CRegion{});
    // output->state->setPresentationMode(Aquamarine::eOutputPresentationMode::AQ_OUTPUT_PRESENTATION_IMMEDIATE);
    // if (!output->commit())
    //     LOG(Log::ERR, "onCursorMoved: tearing and wanted to update cursor, failed.");

    // FIXME: try to do the above. We currently can't just render because drm is a fucking bitch
    // and throws a "nO pRoP cAn Be ChAnGeD dUrInG AsYnC fLiP" on crtc_x
    // this will throw too but fix it if we use sw cursors

    m_tearingState.frameScheduledWhileBusy = true;
}

PHLWINDOW CMonitorScanoutController::solitaryWindow() const {
    return m_solitaryClient.lock();
}

PHLWINDOW CMonitorScanoutController::scanoutWindow() const {
    return m_lastScanout.lock();
}

SP<CWLSurfaceResource> CMonitorScanoutController::scanoutSurface() const {
    const auto WINDOW = m_lastScanout.lock();
    return WINDOW ? WINDOW->wlSurface()->resource() : nullptr;
}

bool CMonitorScanoutController::directScanoutActive() const {
    return m_directScanoutIsActive;
}

bool CMonitorScanoutController::activelyTearing() const {
    return m_tearingState.activelyTearing;
}

void CMonitorScanoutController::onScanoutCommitted(PHLWINDOW window) {
    if (m_lastScanout.expired())
        LOG(Log::DEBUG, "Entered a direct scanout to {:x}: \"{}\"", rc<uintptr_t>(window.get()), window->metadata().title());

    m_lastScanout           = window;
    m_directScanoutIsActive = true;
}

void CMonitorScanoutController::onComposedCommitted() {
    m_directScanoutIsActive = false;
}

void CMonitorScanoutController::onScanoutFailed() {
    m_lastScanout.reset();
}

void CMonitorScanoutController::detectTearingSupport() {
    m_tearingState.canTear = m_monitor->m_output->getBackend()->type() == Aquamarine::AQ_BACKEND_DRM;
}

void CMonitorScanoutController::onSurfaceCommit(PHLWINDOW window, SP<CWLSurfaceResource> surface, bool hadDamage) {
    if (!hadDamage || !surface || m_solitaryClient.lock() != window || !window->canBeTorn() || !m_tearingState.canTear || !surface->m_current.texture)
        return;

    if (m_tearingState.busy)
        m_tearingState.frameScheduledWhileBusy = true;
    else {
        m_tearingState.nextRenderTorn = true;
        Render::renderer()->renderMonitor(m_monitor->m_self.lock());
    }
}

void CMonitorScanoutController::onTornFrameSubmitted() {
    m_tearingState.busy = true;
}

void CMonitorScanoutController::onFrameFailed() {
    m_tearingState.busy = false;
}

bool CMonitorScanoutController::onFrameEvent() {
    recheckSolitary();

    m_tearingState.busy = false;

    if (m_tearingState.activelyTearing && m_solitaryClient.lock() /* can be invalidated by a recheck */) {

        if (!m_tearingState.frameScheduledWhileBusy)
            return false; // we did not schedule a frame yet to be displayed, but we are tearing. Why render?

        m_tearingState.nextRenderTorn          = true;
        m_tearingState.frameScheduledWhileBusy = false;
    }

    return true;
}

uint32_t CMonitorScanoutController::isSolitaryBlocked(bool full) {
    uint32_t reasons = 0;

    if (m_monitor->m_windowTransaction && m_monitor->m_windowTransaction->hasPendingPresentation()) {
        reasons |= SC_TRANSFORM;
        if (!full)
            return reasons;
    }

    const auto PWORKSPACE = m_monitor->m_activeWorkspace;
    if (!PWORKSPACE) {
        reasons |= SC_WORKSPACE;
        return reasons;
    }

    // Monitor considers only FSMODE_FULLSCREEN as FS
    if (Fullscreen::controller()->getFullscreenModes(m_monitor->m_self.lock()).internal != Fullscreen::FSMODE_FULLSCREEN) {
        reasons |= SC_WINDOWED;
        if (!full)
            return reasons;
    }

    if (m_monitor->m_activeSpecialWorkspace) {
        reasons |= SC_SPECIAL;
        if (!full)
            return reasons;
    }

    if (Notification::overlay()->hasAny()) {
        reasons |= SC_NOTIFICATION;
        if (!full)
            return reasons;
    }

    if (ErrorOverlay::overlay()->active() && Desktop::focusState()->monitor() == m_monitor->m_self) {
        reasons |= SC_ERRORBAR;
        if (!full)
            return reasons;
    }

    if (SessionLock::mgr()->isSessionLocked()) {
        reasons |= SC_LOCK;
        if (!full)
            return reasons;
    }

    if (PROTO::data->dndActive()) {
        reasons |= SC_DND;
        if (!full)
            return reasons;
    }

    if (PWORKSPACE->m_alpha->value() != 1.f) {
        reasons |= SC_ALPHA;
        if (!full)
            return reasons;
    }

    if (PWORKSPACE->m_renderOffset->value() != Vector2D{}) {
        reasons |= SC_OFFSET;
        if (!full)
            return reasons;
    }

    const auto PCANDIDATE = Fullscreen::controller()->getFullscreenWindow(m_monitor->m_self.lock());

    if (!PCANDIDATE) {
        reasons |= SC_CANDIDATE;
        return reasons;
    }

    if (!PCANDIDATE->presentation().opaque()) {
        reasons |= SC_OPAQUE;
        if (!full)
            return reasons;
    }

    if (PCANDIDATE->size(Desktop::View::IGeometric::GEOMETRIC_CURRENT) != m_monitor->m_size ||
        PCANDIDATE->position(Desktop::View::IGeometric::GEOMETRIC_CURRENT) != m_monitor->m_position || PCANDIDATE->positionAnimation()->isBeingAnimated() ||
        PCANDIDATE->sizeAnimation()->isBeingAnimated()) {
        reasons |= SC_TRANSFORM;
        if (!full)
            return reasons;
    }

    for (auto const& overlayls : m_monitor->m_layerSurfaceLayers[ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY]) {
        if (overlayls->alpha()[Desktop::View::LS_ALPHA_FADE]->goal() != 0.F) {
            reasons |= SC_OVERLAYS;
            if (!full)
                return reasons;
        }
    }

    for (auto const& fadeout : Desktop::fadingOutState()->fadeouts()) {
        if (!fadeout || fadeout->monitor() != m_monitor->m_self || fadeout->plane() < Desktop::eFadeoutPlane::FADEOUT_PLANE_WINDOW_OVER_FULLSCREEN)
            continue;

        reasons |= SC_FADEOUT;
        if (!full)
            return reasons;
    }

    for (auto const& w : Desktop::windowState()->windows()) {
        if (w == PCANDIDATE || !w->mapped() || !w->acceptsInput() || !w->alphaNonZero())
            continue;

        if (w->m_workspace == PCANDIDATE->m_workspace && w->isFloating() && w->isAllowedOverFullscreen() && w->presentation().intersectsMonitor(m_monitor->m_self.lock())) {
            reasons |= SC_FLOAT;
            if (!full)
                return reasons;
        }
    }

    for (auto const& ws : State::Workspace::state()->workspaces()) {
        if (ws->m_alpha->value() <= 0.F || ws->type() != Workspace::eWorkspaceType::SPECIAL || ws->m_monitor != m_monitor->m_self)
            continue;

        reasons |= SC_WORKSPACES;
        if (!full)
            return reasons;
    }

    // check if it did not open any subsurfaces or shit
    if (!PCANDIDATE->getSolitaryResource())
        reasons |= SC_SURFACES;

    return reasons;
}

void CMonitorScanoutController::recheckSolitary() {
    m_solitaryClient.reset(); // reset it, if we find one it will be set.

    const auto PWORKSPACE = m_monitor->m_activeWorkspace;
    if (!PWORKSPACE)
        return;

    if (isSolitaryBlocked())
        return;

    m_solitaryClient = Fullscreen::controller()->getFullscreenWindow(m_monitor->m_self.lock());
}

uint8_t CMonitorScanoutController::isTearingBlocked(bool full) {
    uint8_t     reasons = 0;

    static auto PTEARINGENABLED = CConfigValue<Config::BOOL>("general:allow_tearing");

    if (!m_tearingState.nextRenderTorn) {
        reasons |= TC_NOT_TORN;
        if (!full)
            return reasons;
    }

    if (!*PTEARINGENABLED) {
        reasons |= TC_USER;
        if (!full) {
            LOG(Log::WARN, "Tearing commit requested but the master switch general:allow_tearing is off, ignoring");
            return reasons;
        }
    }

    if (CMonitorZoomController::zoomFactor(m_monitor->m_cursorZoom->value(), m_monitor->m_zoomAnimProgress->value(),
                                           m_monitor->m_self == State::monitorState()->query().vec(Pointer::mgr()->untransformedPosition()).run()) != 1.F) {
        reasons |= TC_ZOOM;
        if (!full) {
            LOG(Log::WARN, "Tearing commit requested but scale factor is not 1, ignoring");
            return reasons;
        }
    }

    if (!m_tearingState.canTear) {
        reasons |= TC_SUPPORT;
        if (!full) {
            LOG(Log::WARN, "Tearing commit requested but monitor doesn't support it, ignoring");
            return reasons;
        }
    }

    // TODO: remove this when kernel allows tearing + hw cursor updated
    if (Pointer::mgr()->hasVisibleHWCursor(m_monitor->m_self.lock()))
        reasons |= TC_HW_CURSOR;

    if (m_solitaryClient.expired()) {
        reasons |= TC_CANDIDATE;
        return reasons;
    }

    if (!m_solitaryClient->canBeTorn())
        reasons |= TC_WINDOW;

    return reasons;
}

bool CMonitorScanoutController::updateTearing() {
    m_tearingState.activelyTearing = !isTearingBlocked();
    m_tearingState.nextRenderTorn  = false;
    return m_tearingState.activelyTearing;
}

uint16_t CMonitorScanoutController::isDSBlocked(bool full) {
    uint16_t    reasons        = 0;
    static auto PDIRECTSCANOUT = CConfigValue<Config::INTEGER>("render:direct_scanout");
    static auto PNONSHADER     = CConfigValue<Config::INTEGER>("render:non_shader_cm");
    const auto  PWORKSPACE     = m_monitor->m_activeWorkspace;

    if (m_monitor->m_windowTransaction && m_monitor->m_windowTransaction->hasPendingPresentation()) {
        reasons |= DS_BLOCK_TRANSFORM;
        if (!full)
            return reasons;
    }

    // Fast reject for the hot render path; full=true callers still collect
    // the remaining blockers for hyprctl/debug output below.
    if (!canAttemptDirectScanoutFast()) {
        reasons |= DS_BLOCK_CANDIDATE;
        if (!full)
            return reasons;
    }

    if (*PDIRECTSCANOUT == 0) {
        reasons |= DS_BLOCK_USER;
        if (!full)
            return reasons;
    }

    if (*PDIRECTSCANOUT == 2) {
        const auto FSWINDOW = Fullscreen::controller()->getFullscreenWindow(m_monitor->m_self.lock());

        if (!PWORKSPACE || !FSWINDOW || Fullscreen::controller()->getFullscreenModes(FSWINDOW).internal != Fullscreen::FSMODE_FULLSCREEN) {
            reasons |= DS_BLOCK_WINDOWED;
            if (!full)
                return reasons;
        } else if (FSWINDOW->getContentType() != CONTENT_TYPE_GAME) {
            reasons |= DS_BLOCK_CONTENT;
            if (!full)
                return reasons;
        }
    }

    if (!m_monitor->m_mirrors.empty() || m_monitor->isMirror()) {
        reasons |= DS_BLOCK_MIRROR;
        if (!full)
            return reasons;
    }

    if (Screenshare::mgr()->isOutputDSBlocked(m_monitor->m_self.lock())) {
        reasons |= DS_BLOCK_RECORD;
        if (!full)
            return reasons;
    }

    if (Pointer::mgr()->softwareLockedFor(m_monitor->m_self.lock())) {
        reasons |= DS_BLOCK_SW;
        if (!full)
            return reasons;
    }

    const auto PCANDIDATE = m_solitaryClient.lock();
    if (!PCANDIDATE) {
        reasons |= DS_BLOCK_CANDIDATE;
        return reasons;
    }

    if (PCANDIDATE->effects().blocksDirectScanout()) {
        reasons |= DS_BLOCK_TRANSFORM;
        if (!full)
            return reasons;
    }

    if (PCANDIDATE->m_ruleApplicator->noScreenShare().valueOrDefault() && Screenshare::mgr()->isOutputBeingCaptured(m_monitor->m_self.lock())) {
        reasons |= DS_BLOCK_NO_SCREEN_SHARE;
        if (!full)
            return reasons;
    }

    const auto PSURFACE = PCANDIDATE->getSolitaryResource();
    if (!PSURFACE || !PSURFACE->m_current.texture || !PSURFACE->m_current.buffer) {
        reasons |= DS_BLOCK_SURFACE;
        return reasons;
    }

    if (PSURFACE->m_current.bufferSize != m_monitor->m_pixelSize || PSURFACE->m_current.transform != m_monitor->m_transform) {
        reasons |= DS_BLOCK_TRANSFORM;
        if (!full)
            return reasons;
    }

    // we can't scanout shm buffers, nor yuv, as we don't set the plane's color encoding.
    const auto params = PSURFACE->m_current.buffer->dmabuf();
    if (!params.success || !PSURFACE->m_current.texture->isDMA() /* dmabuf */ || NFormatUtils::isFormatYUV(params.format)) {
        reasons |= DS_BLOCK_DMA;
        if (!full)
            return reasons;
    }

    const auto& CM           = PSURFACE->m_colorManagement;
    const bool  surfaceIsHDR = CM.valid() && CM->isHDR();

    if (CM.valid() && !CM->isScanoutable())
        reasons |= DS_BLOCK_CM; // block content the display can't decode
    else if (surfaceIsHDR != m_monitor->inHDR())
        reasons |= DS_BLOCK_CM; // block content that doesn't match the monitor's mode
    else if (*PNONSHADER != CM_NS_IGNORE) {
        if (!surfaceIsHDR && m_monitor->needsCM() && !m_monitor->canNoShaderCM(true))
            reasons |= DS_BLOCK_CM; // block SDR that needs CM while non-shader CM isn't available
        else if (surfaceIsHDR && CM->imageDescription().getPrimaries() != NColorPrimaries::BT2020)
            reasons |= DS_BLOCK_CM; // block HDR with primaries other than the signalled ones
    }

    return reasons;
}

bool CMonitorScanoutController::attemptDirectScanout() {
    static const auto PSAME     = CConfigValue<Config::BOOL>("debug:ds_handle_same_buffer");
    static const auto PSAMEFIFO = CConfigValue<Config::BOOL>("debug:ds_handle_same_buffer_fifo");

    const auto        blockedReason = isDSBlocked();
    if (blockedReason)
        return false;

    const auto PCANDIDATE = m_solitaryClient.lock();
    const auto PSURFACE   = PCANDIDATE->getSolitaryResource();
    auto       PBUFFER    = PSURFACE->m_current.buffer.m_buffer;

    // #TODO this entire bit needs figuring out, vrr goes down the drain without it
    if (PBUFFER == m_monitor->m_output->state->state().buffer && *PSAME) {
        PSURFACE->presentFeedback(Time::steadyNow(), m_monitor->m_self.lock());
        PROTO::presentation->tagQueued(m_monitor->m_self.lock(), 0, m_tearingState.activelyTearing, m_monitor->m_vrrActive);

        const bool CURSORUPDATED = m_scanoutNeedsCursorUpdate;
        if (m_scanoutNeedsCursorUpdate) {
            if (!m_monitor->m_output->test()) {
                LOG(Log::TRACE, "attemptDirectScanout: failed basic test on cursor update");
                return false;
            }

            if (!m_monitor->m_output->commit()) {
                LOG(Log::TRACE, "attemptDirectScanout: failed to commit cursor update");
                m_lastScanout.reset();
                return false;
            }

            m_scanoutNeedsCursorUpdate = false;
        }

        //#TODO this entire bit is bootleg deluxe, above bit is to not make vrr go down the drain, returning early here means fifo gets forever locked.
        if (PSURFACE->m_fifo && !m_tearingState.activelyTearing && *PSAMEFIFO)
            PSURFACE->m_stateQueue.unlockFirst(LOCK_REASON_FIFO);

        // unchanged buffer, only serve captures if the cursor moved or it's their first frame
        if (Screenshare::mgr())
            Screenshare::mgr()->onOutputCommit(m_monitor->m_self.lock(), false, CURSORUPDATED);

        return true;
    }

    const auto params = PSURFACE->m_current.buffer->dmabuf();

    LOG(Log::TRACE, "attemptDirectScanout: surface {:x} passed, will attempt, buffer {} fmt: {} -> {} (mod {})", rc<uintptr_t>(PSURFACE.get()),
        rc<uintptr_t>(PSURFACE->m_current.buffer.m_buffer.get()), NFormatUtils::drmFormatToString(m_monitor->m_drmFormat), NFormatUtils::drmFormatToString(params.format),
        NFormatUtils::drmModifierName(params.modifier));

    // FIXME: make sure the buffer actually follows the available scanout dmabuf formats
    // and comes from the appropriate device. This may implode on multi-gpu!!

    // entering into scanout, so save monitor format
    if (m_lastScanout.expired())
        m_monitor->m_prevDrmFormat = m_monitor->m_drmFormat;

    const auto  previousFormat           = m_monitor->m_drmFormat;
    const auto  previousBuffer           = m_monitor->m_output->state->state().buffer;
    const auto  previousPresentationMode = m_monitor->m_output->state->state().presentationMode;
    bool        scanoutCommitted         = false;
    CScopeGuard rollbackState            = {[this, previousFormat, previousBuffer, previousPresentationMode, &scanoutCommitted]() {
        if (scanoutCommitted)
            return;

        m_monitor->m_drmFormat = previousFormat;
        m_monitor->m_output->state->setFormat(previousFormat);
        m_monitor->m_output->state->setBuffer(previousBuffer);
        m_monitor->m_output->state->setPresentationMode(previousPresentationMode);
        m_monitor->m_output->state->resetExplicitFences();
    }};

    const bool  NEEDS_TEST = !m_lastScanout || m_monitor->m_drmFormat != params.format; // do not retest while it's active
    if (m_monitor->m_drmFormat != params.format) {
        m_monitor->m_output->state->setFormat(params.format);
        m_monitor->m_drmFormat = params.format;
    }

    m_monitor->m_output->state->setBuffer(PBUFFER);
    LOG(Log::TRACE, "attemptDirectScanout: setting presentation mode");
    m_monitor->m_output->state->setPresentationMode(m_tearingState.activelyTearing ? Aquamarine::eOutputPresentationMode::AQ_OUTPUT_PRESENTATION_IMMEDIATE :
                                                                                     Aquamarine::eOutputPresentationMode::AQ_OUTPUT_PRESENTATION_VSYNC);

    if (NEEDS_TEST && !m_monitor->m_output->test()) {
        LOG(Log::TRACE, "attemptDirectScanout: failed basic test");
        return false;
    }

    PSURFACE->presentFeedback(Time::steadyNow(), m_monitor->m_self.lock());

    auto    damageTransaction = m_monitor->m_damage.beginTransaction();
    CRegion scanoutDamage     = damageTransaction.getBufferDamage(1);
    // the ring is in transformed space, the fb we hand to KMS is in pixel space
    scanoutDamage.transform(Math::wlTransformToHyprutils(Math::invertTransform(m_monitor->m_transform)), m_monitor->m_transformedSize.x, m_monitor->m_transformedSize.y);
    // expand to not miss pixels from rounding, being a bit over is safe, going below is stale pixels.
    scanoutDamage.expand(1).intersect(CBox{{}, m_monitor->m_pixelSize});
    m_monitor->m_output->state->addDamage(scanoutDamage);

    // multigpu needs a fence to trigger fence syncing blits and also committing with the recreated dgpu fence
    if ((Render::renderer()->features() & GPU::eGPUFeature::EXPLICIT_SYNC) && m_monitor->isMultiGPU()) {
        auto sync = Render::renderer()->createSyncFDManager();

        if (sync && sync->isValid()) {
            m_monitor->m_inFence = sync->takeFd();
            m_monitor->m_output->state->setExplicitInFence(m_monitor->m_inFence.get());
        } else {
            m_monitor->m_inFence.reset();
            m_monitor->m_output->state->resetExplicitFences(); // good luck.
        }
    } else
        m_monitor->m_output->state->resetExplicitFences();

    // no need to do explicit sync here as surface current can only ever be ready to read

    COutputCommitCoordinator::SFrame frame{
        .kind              = COutputCommitCoordinator::FRAME_DIRECT_SCANOUT,
        .damage            = std::move(damageTransaction),
        .scanoutCandidate  = PCANDIDATE,
        .rollbackSwapchain = false,
        .tearing           = m_tearingState.activelyTearing,
        .vrr               = m_monitor->m_vrrActive,
        .previousFormat    = previousFormat,
    };

    const auto result = m_monitor->m_commitCoordinator->submit(std::move(frame));
    if (result == COutputCommitCoordinator::SUBMIT_FAILED) {
        LOG(Log::TRACE, "attemptDirectScanout: failed to scanout surface");
        m_lastScanout.reset();
        return false;
    }

    scanoutCommitted = true;

    if (m_tearingState.activelyTearing)
        m_tearingState.busy = true;

    m_scanoutNeedsCursorUpdate = false;

    if (!PBUFFER->lockedByBackend || PBUFFER->m_hlEvents.backendRelease)
        return true;

    // lock buffer while DRM/KMS is using it, then release it when page flip happens since DRM/KMS should be done by then
    // btw buffer's syncReleaser will take care of signaling release point, so we don't do that here
    PBUFFER->lock();
    PBUFFER->onBackendRelease([wb = WP<IHLBuffer>{PBUFFER}] {
        if (wb)
            wb->unlock();
    });

    return true;
}

void CMonitorScanoutController::handleDSleave() {
    LOG(Log::DEBUG, "Left a direct scanout.");
    m_lastScanout.reset();
    m_monitor->m_colorController->invalidate(); // recalc fs settings
    m_directScanoutIsActive = false;

    // reset DRM format, but only if needed since it might modeset
    if (m_monitor->m_output->state->state().drmFormat != m_monitor->m_prevDrmFormat)
        m_monitor->m_output->state->setFormat(m_monitor->m_prevDrmFormat);

    m_monitor->m_drmFormat   = m_monitor->m_prevDrmFormat;
    m_monitor->m_blurFBDirty = true;
    m_monitor->m_damage.damageEntire();

    // if swapchain in DS is an 8-bit format whilst we are configured for 10-bit, we may see a visible flicker
    // when leaving DS. Update the swapchain format here before any further rendering to avoid that
    m_monitor->m_state.updateSwapchain();
}

bool CMonitorScanoutController::canAttemptDirectScanoutFast() const {
    return !m_solitaryClient.expired() || !m_lastScanout.expired() || m_directScanoutIsActive;
}
