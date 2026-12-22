#include "ScreenshareManager.hpp"
#include "WorkspaceCaptureSource.hpp"
#include "../pointer/PointerManager.hpp"
#include "../seat/SeatManager.hpp"
#include "../sessionLock/SessionLockManager.hpp"
#include "../permissions/DynamicPermissionManager.hpp"
#include "../protocols/platform/surface/ColorManagement.hpp"
#include "../render/Renderer.hpp"
#include "../render/SceneResources.hpp"
#include "../render/scene/SceneSelection.hpp"
#include "../render/OpenGL.hpp"
#include "../output/Monitor.hpp"
#include "../state/MonitorState.hpp"
#include "../workspace/HLWorkspace.hpp"
#include "../desktop/view/window/Window.hpp"
#include "../desktop/view/window/WindowPresentation.hpp"
#include "../desktop/state/FocusState.hpp"
#include "../render/pass/ClearPassElement.hpp"
#include "../render/pass/RectPassElement.hpp"
#include "helpers/cm/ColorManagement.hpp"
#include "../fullscreen/FullscreenController.hpp"
#include "../desktop/state/WindowState.hpp"
#include "../desktop/state/LayerState.hpp"
#include "../output/Damage.hpp"
#include "../output/MonitorScanoutController.hpp"
#include <hyprutils/math/Region.hpp>
#include <hyprgraphics/egl/Egl.hpp>
#include <hyprland-workspace-image-capture-source-v1.hpp>

using namespace Hyprgraphics::Egl;
using namespace Screenshare;
using namespace Desktop::View;

CScreenshareFrame::CScreenshareFrame(WP<CScreenshareSession> session, bool overlayCursor, bool isFirst) :
    m_session(session), m_bufferSize(m_session->bufferSize()), m_overlayCursor(overlayCursor), m_isFirst(isFirst) {
    ;
}

CScreenshareFrame::~CScreenshareFrame() {
    if (m_failed || !m_shared)
        return;

    if (!m_copied && m_callback) {
        FScreenshareCallback cb;
        std::swap(cb, m_callback);
        cb(RESULT_NOT_COPIED);
    }
}

bool CScreenshareFrame::done() const {
    if (m_session.expired() || m_session->m_stopped)
        return true;

    if (m_session->m_type == SHARE_NONE || m_bufferSize == Vector2D(0, 0))
        return true;

    if (m_failed || m_copied)
        return true;

    if (m_session->m_type == SHARE_MONITOR && !m_session->monitor())
        return true;

    if (m_session->m_type == SHARE_REGION && !m_session->monitor())
        return true;

    if (m_session->m_type == SHARE_WORKSPACE && !m_session->monitor())
        return true;

    if (m_session->m_type == SHARE_WINDOW && (!m_session->monitor() || !validMapped(m_session->m_window)))
        return true;

    if (!m_shared)
        return false;

    if (!m_buffer || !m_buffer->m_resource || !m_buffer->m_resource->good())
        return true;

    if (!m_callback)
        return true;

    return false;
}

eScreenshareError CScreenshareFrame::share(SP<IHLBuffer> buffer, const CRegion& clientDamage, FScreenshareCallback callback) {
    if UNLIKELY (done())
        return ERROR_STOPPED;

    if UNLIKELY (!m_session->monitor() || !State::monitorState()->contains(m_session->monitor())) {
        LOG(Log::ERR, "Client requested sharing of a monitor that is gone");
        m_failed = true;
        return ERROR_STOPPED;
    }

    if UNLIKELY (m_session->m_type == SHARE_WINDOW && !validMapped(m_session->m_window)) {
        LOG(Log::ERR, "Client requested sharing of window that is gone or not shareable!");
        m_failed = true;
        return ERROR_STOPPED;
    }

    if UNLIKELY (!buffer || !buffer->m_resource || !buffer->m_resource->good()) {
        LOG(Log::ERR, "Client requested sharing to an invalid buffer");
        return ERROR_NO_BUFFER;
    }

    if UNLIKELY (m_bufferSize != m_session->bufferSize()) {
        LOG(Log::ERR, "Client requested sharing with stale buffer constraints");
        return ERROR_BUFFER_SIZE;
    }

    if UNLIKELY (buffer->size != m_bufferSize) {
        LOG(Log::ERR, "Client requested sharing to an invalid buffer size");
        return ERROR_BUFFER_SIZE;
    }

    uint32_t bufFormat;
    if (buffer->dmabuf().success)
        bufFormat = buffer->dmabuf().format;
    else if (buffer->shm().success)
        bufFormat = buffer->shm().format;
    else {
        LOG(Log::ERR, "Client requested sharing to an invalid buffer");
        return ERROR_NO_BUFFER;
    }

    if (std::ranges::count_if(m_session->allowedFormats(), [&](const DRMFormat& format) { return format == bufFormat; }) == 0) {
        LOG(Log::ERR, "Invalid format {} in {:x}", bufFormat, (uintptr_t)this);
        return ERROR_BUFFER_FORMAT;
    }

    m_buffer   = buffer;
    m_callback = callback;
    m_shared   = true;

    if (m_session->m_type == SHARE_MONITOR || m_session->m_type == SHARE_REGION) {
        const auto PMONITOR = m_session->monitor();
        if (PMONITOR)
            PMONITOR->addDamage(PMONITOR->resources()->pendingMirrorFBDamage());
    }

    // schedule a frame so that when a screenshare starts it isn't black until the output is updated
    if (m_isFirst || m_session->m_type == SHARE_WINDOW || m_session->m_type == SHARE_WORKSPACE) {
        const auto PMONITOR = m_session->monitor();
        if (PMONITOR)
            PMONITOR->scheduleFrame(Aquamarine::IOutput::AQ_SCHEDULE_NEEDS_FRAME);
        Monitor::Damage::monitor(PMONITOR);
    }

    // TODO: add a damage ring for output damage since last shared frame
    CRegion frameDamage = CRegion(0, 0, m_bufferSize.x, m_bufferSize.y);

    // copy everything on the first frame
    if (m_isFirst)
        m_damage = CRegion(0, 0, m_bufferSize.x, m_bufferSize.y);
    else
        m_damage = frameDamage.add(clientDamage);

    m_damage.intersect(0, 0, m_bufferSize.x, m_bufferSize.y);

    return ERROR_NONE;
}

void CScreenshareFrame::copy() {
    if (Render::renderer()->context().active() || done() || m_copyInFlight)
        return;

    // tell client to send presented timestamp
    // TODO: is this right? this is right after we commit to aq, not when page flip happens..
    m_callback(RESULT_TIMESTAMP);

    if (Render::renderer()->context().active())
        return;

    // store a snapshot before the permission popup so we don't break screenshots
    const auto PERM = Permissions::mgr()->clientPermissionMode(m_session->m_client, PERMISSION_TYPE_SCREENCOPY);
    if (PERM == PERMISSION_RULE_ALLOW_MODE_PENDING) {
        if (m_session->m_type != SHARE_WORKSPACE && (!m_session->m_tempFB || !m_session->m_tempFB->isAllocated()))
            storeTempFB();

        // don't copy a frame while allow is pending because screenshot tools will only take the first frame we give, which is empty
        return;
    }

    if (m_session->m_type == SHARE_WORKSPACE && (PERM == PERMISSION_RULE_ALLOW_MODE_DENY || m_bufferSize != m_session->bufferSize())) {
        m_failed = true;
        m_callback(RESULT_NOT_COPIED);
        return;
    }

    if (m_buffer->shm().success)
        m_failed = !copyShm();
    else if (m_buffer->dmabuf().success)
        m_failed = !copyDmabuf();

    if (!m_failed) {
        // screensharing has started again
        m_session->screenshareEvents(true);
        m_session->m_shareStopTimer->updateTimeout(std::chrono::milliseconds(500)); // check in half second
    } else
        m_callback(RESULT_NOT_COPIED);
}

void CScreenshareFrame::renderMonitor(Render::CRenderContext& ctx) {
    if ((m_session->m_type != SHARE_MONITOR && m_session->m_type != SHARE_REGION) || done())
        return;

    const auto        PMONITOR = m_session->monitor();

    const auto        SCANOUT = scanoutSource();

    SP<GPU::ITexture> TEXTURE;
    if (!SCANOUT) {
        TEXTURE = ctx.m_data.pMonitor->resources()->getMirrorTexture();
        if (!TEXTURE) {
            LOG(Log::ERR, "Invalid source texture");
            return;
        }

        if (!TEXTURE->m_imageDescription)
            LOG(Log::ERR, "CM: FIXME no source image description for screenshare");

        if (!ctx.m_data.currentFB->imageDescription())
            LOG(Log::ERR, "CM: FIXME no target image description for screenshare");

        if (TEXTURE->m_imageDescription && ctx.m_data.currentFB->imageDescription())
            LOG(Log::TRACE, "CM: screenshot renderMonitor {} -> {}", TEXTURE->m_imageDescription->value(), ctx.m_data.currentFB->imageDescription()->value());
    }

    const bool IS_CM_AWARE = PROTO::colorManagement && PROTO::colorManagement->isClientCMAware(m_session->m_client);
    ctx.m_data.fbSize      = m_bufferSize;
    Render::renderer()->setProjectionType(ctx, Render::RPT_EXPORT);
    ctx.m_data.transformDamage = false;
    ctx.m_data.noSimplify      = true;
    Render::renderer()->setViewport(0, 0, m_bufferSize.x, m_bufferSize.y);

    const auto OLD                 = ctx.m_data.renderModif.enabled;
    ctx.m_data.renderModif.enabled = false;
    Render::renderer()->startRenderPass(ctx);
    if (SCANOUT) {
        ctx.m_blockSurfaceFeedback = true; // ds already sent feedback for this buffer
        Render::renderer()->renderWindow(ctx, SCANOUT, PMONITOR, SCANOUT->presentation().renderPresentation(nullptr), Time::steadyNow(), false, Render::RENDER_PASS_ALL, true,
                                         true);
    } else {
        // render monitor texture
        CBox monbox = CBox{{}, PMONITOR->m_transformedSize}.translate(-m_session->m_captureBox.pos());
        Render::renderer()->draw(ctx,
                                 CTexPassElement::SRenderData{
                                     .tex          = TEXTURE,
                                     .box          = monbox,
                                     .cmBackToSRGB = !IS_CM_AWARE,
                                 },
                                 {0, 0, m_bufferSize.x, m_bufferSize.y});
    }
    ctx.m_data.renderModif.enabled = OLD;

    // render black boxes for noscreenshare
    // the mirror texture is post-zoom, so the boxes need the same zoom transform
    const auto& ZOOM = PMONITOR->m_zoomController;

    auto        hidePopups = [&](Vector2D popupBaseOffset) {
        return [&, popupBaseOffset](WP<Desktop::View::CPopup> popup, void*) {
            if (!popup->wlSurface() || !popup->wlSurface()->resource() || !popup->mapped() || !popup->acceptsInput() || !popup->alphaNonZero())
                return;

            const auto popRel = popup->coordsRelativeToParent();
            popup->wlSurface()->resource()->breadthfirst(
                [&](SP<CWLSurfaceResource> surf, const Vector2D& localOff, void*) {
                    const auto size    = surf->m_current.size;
                    const auto surfBox = ZOOM.applyLastZoom(CBox{popupBaseOffset + popRel + localOff, size}.translate(-PMONITOR->m_position).scale(PMONITOR->m_scale))
                                             .translate(-m_session->m_captureBox.pos());

                    if LIKELY (surfBox.w > 0 && surfBox.h > 0)
                        Render::renderer()->draw(ctx, CRectPassElement::SRectData{.box = surfBox, .color = Colors::BLACK}, surfBox);
                },
                nullptr);
        };
    };

    for (auto const& l : Desktop::layerState()->layers()) {
        if (!l->m_ruleApplicator->noScreenShare().valueOrDefault())
            continue;

        if UNLIKELY (!l->mapped() || !l->acceptsInput() || !l->alphaNonZero())
            continue;

        const auto REALPOS  = l->position(Desktop::View::IGeometric::GEOMETRIC_CURRENT);
        const auto REALSIZE = l->size(Desktop::View::IGeometric::GEOMETRIC_CURRENT);

        const auto noScreenShareBox =
            ZOOM.applyLastZoom(CBox{REALPOS.x, REALPOS.y, std::max(REALSIZE.x, 5.0), std::max(REALSIZE.y, 5.0)}.translate(-PMONITOR->m_position).scale(PMONITOR->m_scale))
                .translate(-m_session->m_captureBox.pos());

        Render::renderer()->draw(ctx, CRectPassElement::SRectData{.box = noScreenShareBox, .color = Colors::BLACK}, noScreenShareBox);

        const auto     geom            = l->m_geometry;
        const Vector2D popupBaseOffset = REALPOS - Vector2D{geom.pos().x, geom.pos().y};
        if (l->popupHead())
            l->popupHead()->breadthfirst(hidePopups(popupBaseOffset), nullptr);
    }

    for (auto const& w : Desktop::windowState()->windows()) {
        if (!w->m_ruleApplicator->noScreenShare().valueOrDefault())
            continue;

        if (!w->presentation().visibleOn(PMONITOR))
            continue;

        if (w->isHidden())
            continue;

        const auto PWORKSPACE = w->m_workspace;

        if UNLIKELY (!PWORKSPACE && w->presentation().alphaValue(WINDOW_ALPHA_FADE) * w->presentation().alphaValue(WINDOW_ALPHA_FULLSCREEN) != 0.f)
            continue;

        const auto renderOffset = PWORKSPACE && !(w->m_state & WINDOW_STATE_PINNED) ? PWORKSPACE->m_renderOffset->value() : Vector2D{};
        const auto REALSIZE     = w->size(Desktop::View::IGeometric::GEOMETRIC_CURRENT);
        const auto REALPOS      = w->position(Desktop::View::IGeometric::GEOMETRIC_CURRENT) + renderOffset;
        const auto noScreenShareBox =
            ZOOM.applyLastZoom(CBox{REALPOS.x, REALPOS.y, std::max(REALSIZE.x, 5.0), std::max(REALSIZE.y, 5.0)}.translate(-PMONITOR->m_position).scale(PMONITOR->m_scale))
                .round()
                .translate(-m_session->m_captureBox.pos());

        // seems like rounding doesn't play well with how we manipulate the box position to render regions causing the window to leak through
        const auto dontRound     = m_session->m_captureBox.pos() != Vector2D() || Fullscreen::controller()->isFullscreen(w, Fullscreen::FSMODE_FULLSCREEN);
        const auto rounding      = dontRound ? Math::SCornerRadii{} : w->presentation().surfaceRounding() * PMONITOR->m_scale;
        const auto roundingPower = dontRound ? 2.0f : w->presentation().roundingPower();

        Render::renderer()->draw(ctx,
                                 CRectPassElement::SRectData{
                                     .box           = noScreenShareBox,
                                     .color         = Colors::BLACK,
                                     .round         = rounding,
                                     .roundingPower = roundingPower,
                                 },
                                 noScreenShareBox);

        if (w->backend().isX11() || !w->popupHead())
            continue;

        const auto     GEOM            = w->backend().geometry().box;
        const Vector2D popupBaseOffset = REALPOS - GEOM.pos();

        w->popupHead()->breadthfirst(hidePopups(popupBaseOffset), nullptr);
    }

    if (m_overlayCursor) {
        CRegion    fakeDamage    = {0, 0, m_bufferSize.x, m_bufferSize.y};
        Vector2D   cursorPos     = Pointer::mgr()->untransformedPosition() - PMONITOR->m_position - m_session->m_captureBox.pos() / PMONITOR->m_scale;
        const auto BLOCKFEEDBACK = std::exchange(ctx.m_blockSurfaceFeedback, false);
        Pointer::mgr()->renderSoftwareCursorsFor(ctx, PMONITOR, Time::steadyNow(), fakeDamage, cursorPos, true);
        ctx.m_blockSurfaceFeedback = BLOCKFEEDBACK;
    }
}

void CScreenshareFrame::renderWindow(Render::CRenderContext& ctx) {
    if (m_session->m_type != SHARE_WINDOW || done())
        return;

    const auto PWINDOW  = m_session->m_window.lock();
    const auto PMONITOR = m_session->monitor();

    const auto NOW = Time::steadyNow();

    // TODO: implement a monitor independent render mode to buffer that does this in CHyprRenderer::begin() or something like that
    ctx.m_data.fbSize = m_bufferSize;
    Render::renderer()->setProjectionType(ctx, Render::RPT_EXPORT);
    ctx.m_data.transformDamage = false;
    Render::renderer()->setViewport(0, 0, m_bufferSize.x, m_bufferSize.y);

    ctx.m_blockSurfaceFeedback = PWINDOW->presentation().visible(); // block the feedback to avoid spamming the surface if it's visible
    Render::renderer()->renderWindow(ctx, PWINDOW, PMONITOR, PWINDOW->presentation().renderPresentation(nullptr), NOW, false, Render::RENDER_PASS_ALL, true, true);

    if (!m_overlayCursor)
        return;

    auto pointerSurfaceResource = Seat::mgr()->state().pointerFocus.lock();

    if (!pointerSurfaceResource)
        return;

    auto pointerSurface = Desktop::View::CWLSurface::fromResource(pointerSurfaceResource);
    if (!pointerSurface)
        return;

    auto box = pointerSurface->getSurfaceBoxGlobal();
    if (!box.has_value() || box->intersection(m_session->m_window->getFullWindowBoundingBox()).empty())
        return;

    if (Desktop::focusState()->window() != m_session->m_window)
        return;

    CRegion    fakeDamage    = {0, 0, INT16_MAX, INT16_MAX};
    const auto BLOCKFEEDBACK = std::exchange(ctx.m_blockSurfaceFeedback, false);
    Pointer::mgr()->renderSoftwareCursorsFor(ctx, PMONITOR->m_self.lock(), NOW, fakeDamage,
                                             Pointer::mgr()->untransformedPosition() - PWINDOW->position(Desktop::View::IGeometric::GEOMETRIC_CURRENT), true, true);
    ctx.m_blockSurfaceFeedback = BLOCKFEEDBACK;
}

void CScreenshareFrame::renderWorkspace(Render::CRenderContext& ctx) {
    const auto WORKSPACE = m_session->m_workspace->workspace();
    const auto MONITOR   = ctx.m_data.pMonitor.lock();
    if (!WORKSPACE || WORKSPACE->m_monitor != MONITOR || SessionLock::mgr()->isSessionLocked())
        return;

    const auto MODE = m_session->m_workspace->mode() == HYPRLAND_WORKSPACE_IMAGE_CAPTURE_SOURCE_MANAGER_V1_CAPTURE_MODE_WINDOWS_ONLY ? Render::eSceneMode::WORKSPACE_WINDOWS :
                                                                                                                                       Render::eSceneMode::WORKSPACE_WITH_SHELL;
    const auto NOW  = Time::steadyNow();
    Render::renderer()->startRenderPass(ctx);
    Render::renderer()->renderWorkspace(ctx, WORKSPACE, NOW, MODE);

    if (!m_overlayCursor || (MONITOR->m_activeWorkspace != WORKSPACE && MONITOR->m_activeSpecialWorkspace != WORKSPACE))
        return;

    CRegion damage{0, 0, m_bufferSize.x, m_bufferSize.y};
    Pointer::mgr()->renderSoftwareCursorsFor(ctx, MONITOR, NOW, damage, Pointer::mgr()->untransformedPosition() - MONITOR->m_position, true, true);
}

void CScreenshareFrame::render(Render::CRenderContext& ctx) {
    const auto PERM = Permissions::mgr()->clientPermissionMode(m_session->m_client, PERMISSION_TYPE_SCREENCOPY);

    // Removed sources keep their last export size even if the output changes size.
    // Clear all scene scratch, not just the frozen export rectangle.
    const auto CLEAR_SIZE  = m_session->m_type == SHARE_WORKSPACE ? ctx.m_data.currentFB->m_size : m_bufferSize;
    CRegion    frameRegion = {0, 0, CLEAR_SIZE.x, CLEAR_SIZE.y};
    Render::renderer()->draw(ctx, CClearPassElement::SClearData{{0, 0, 0, 0}}, frameRegion);

    if (m_session->m_type == SHARE_WORKSPACE) {
        if (PERM == PERMISSION_RULE_ALLOW_MODE_ALLOW)
            renderWorkspace(ctx);
        return;
    }

    if (PERM == PERMISSION_RULE_ALLOW_MODE_PENDING)
        return;

    bool windowShareDenied = m_session->m_type == SHARE_WINDOW && m_session->m_window->m_ruleApplicator && m_session->m_window->m_ruleApplicator->noScreenShare().valueOrDefault();
    Render::renderer()->startRenderPass(ctx);
    if (PERM == PERMISSION_RULE_ALLOW_MODE_DENY || windowShareDenied) {
        const auto DENIEDTEX = Render::renderer()->screencopyDeniedTexture();
        CBox       texbox    = CBox{m_bufferSize / 2.F, DENIEDTEX->m_size}.translate(-DENIEDTEX->m_size / 2.F);
        Render::renderer()->draw(ctx, CTexPassElement::SRenderData{.tex = DENIEDTEX, .box = texbox}, texbox);
        return;
    }

    if (m_session->m_tempFB && m_session->m_tempFB->isAllocated()) {
        CBox texbox = {{}, m_bufferSize};
        Render::renderer()->draw(ctx, CTexPassElement::SRenderData{.tex = m_session->m_tempFB->getTexture(), .box = texbox}, texbox);
        m_session->m_tempFB->release();
        return;
    }

    switch (m_session->m_type) {
        case SHARE_REGION: // TODO: could this be better? this is how screencopy works
        case SHARE_MONITOR: renderMonitor(ctx); break;
        case SHARE_WINDOW: renderWindow(ctx); break;
        case SHARE_NONE:
        default: return;
    }
}

bool CScreenshareFrame::beginCopy(SP<Render::IFramebuffer> framebuffer) {
    const bool             WORKSPACE = m_session->m_type == SHARE_WORKSPACE;
    Render::SRenderOptions options;
    if (WORKSPACE) {
        if (!m_session->m_sceneResources)
            m_session->m_sceneResources = makeShared<Render::CSceneResources>(Render::renderer()->createFB("workspace capture blur"),
                                                                              Render::SSceneBufferDescription{
                                                                                  .format           = DRM_FORMAT_ARGB8888,
                                                                                  .imageDescription = NColorManagement::DEFAULT_SRGB_IMAGE_DESCRIPTION,
                                                                              });
        options.sceneResources = m_session->m_sceneResources;
    }

    // beginRender may replace scene damage. Preserve the client's export damage.
    CRegion damage = m_damage;
    if (!Render::renderer()->beginRender(m_session->monitor(), damage, framebuffer ? Render::RENDER_MODE_FULL_FAKE : Render::RENDER_MODE_TO_BUFFER,
                                         framebuffer ? nullptr : m_buffer, framebuffer, !WORKSPACE, options))
        return false;

    auto& ctx = Render::renderer()->context();
    ctx.m_data.outFB->setImageDescription(NColorManagement::getDefaultImageDescription());
    ctx.m_data.blockScreenShader = true;
    ctx.m_renderingCapture       = WORKSPACE;
    ctx.m_blockSurfaceFeedback   = WORKSPACE;
    ctx.m_captureTonemap         = true;
    return true;
}

bool CScreenshareFrame::copyDmabuf() {
    if (Render::renderer()->context().active() || done())
        return false;

    if (!beginCopy()) {
        LOG(Log::ERR, "Can't copy: failed to begin rendering to dma frame");
        return false;
    }
    bool                      finishing = false;
    const Render::CScopeGuard cleanup([&] {
        if (!finishing)
            Render::renderer()->abortRender();
    });
    auto&                     ctx = Render::renderer()->context();
    render(ctx);

    m_copyInFlight = true;

    finishing = true;
    Render::renderer()->endRender([self = m_self]() {
        if (!self || self.expired())
            return;

        self->m_copyInFlight = false;

        if (self->m_copied)
            return;

        LOG(Log::TRACE, "Copied frame via dma");
        self->m_callback(RESULT_COPIED);
        self->m_copied = true;
    });

    return true;
}

bool CScreenshareFrame::copyShm() {
    if (Render::renderer()->context().active() || done())
        return false;

    auto       shm = m_buffer->shm();

    const auto PFORMAT = getPixelFormatFromDRM(shm.format);
    if (!PFORMAT) {
        LOG(Log::ERR, "Can't copy: failed to find a pixel format");
        return false;
    }

    auto outFB = Render::renderer()->createFB();
    if (!outFB || !outFB->alloc(m_bufferSize.x, m_bufferSize.y, shm.format))
        return false;
    outFB->setImageDescription(NColorManagement::getDefaultImageDescription());

    if (!beginCopy(outFB)) {
        LOG(Log::ERR, "Can't copy: failed to begin rendering");
        return false;
    }
    bool                      finishing = false;
    const Render::CScopeGuard cleanup([&] {
        if (!finishing)
            Render::renderer()->abortRender();
    });

    auto&                     ctx = Render::renderer()->context();
    render(ctx);

    finishing = true;
    Render::renderer()->endRender();
    Render::renderer()->syncPendingBufferUses();

    bool readSucceeded = true;
    m_damage.forEachRect([&](const auto& rect) {
        if (!readSucceeded)
            return;

        int width  = rect.x2 - rect.x1;
        int height = rect.y2 - rect.y1;
        if (!outFB->readPixels(m_buffer, rect.x1, rect.y1, width, height))
            readSucceeded = false;
    });

    if (!readSucceeded) {
        LOG(Log::ERR, "Can't copy: failed to read pixels to shm");
        return false;
    }

    if (!m_copied) {
        LOG(Log::TRACE, "Copied frame via shm");
        m_callback(RESULT_COPIED);
        m_copied = true;
    }

    return true;
}

void CScreenshareFrame::storeTempFB() {
    if (Render::renderer()->context().active())
        return;

    if (!m_session->m_tempFB)
        m_session->m_tempFB = Render::renderer()->createFB();
    m_session->m_tempFB->alloc(m_bufferSize.x, m_bufferSize.y);
    m_session->m_tempFB->setImageDescription(NColorManagement::getDefaultImageDescription());

    CRegion fakeDamage = {0, 0, m_bufferSize.x, m_bufferSize.y};

    if (!Render::renderer()->beginFullFakeRender(m_session->monitor(), fakeDamage, m_session->m_tempFB)) {
        LOG(Log::ERR, "Can't copy: failed to begin rendering to temp fb");
        return;
    }
    bool                      finishing = false;
    const Render::CScopeGuard cleanup([&] {
        if (!finishing)
            Render::renderer()->abortRender();
    });

    auto&                     ctx = Render::renderer()->context();
    ctx.m_captureTonemap          = true;
    switch (m_session->m_type) {
        case SHARE_REGION: // TODO: could this be better? this is how screencopy works
        case SHARE_MONITOR: renderMonitor(ctx); break;
        case SHARE_WINDOW: renderWindow(ctx); break;
        case SHARE_NONE:
        default: return;
    }

    finishing = true;
    Render::renderer()->endRender();
    Render::renderer()->syncPendingBufferUses();
}

PHLWINDOW CScreenshareFrame::scanoutSource() const {
    // regions would need the window offset by the capture box, they stay on the mirror fb
    if (m_session.expired() || m_session->m_type != SHARE_MONITOR)
        return nullptr;

    const auto PMONITOR = m_session->monitor();
    if (!PMONITOR || !PMONITOR->scanout().m_directScanoutIsActive)
        return nullptr;

    const auto PWINDOW = PMONITOR->scanout().m_lastScanout.lock();
    if (!PWINDOW || PWINDOW->m_ruleApplicator->noScreenShare().valueOrDefault())
        return nullptr;

    return PWINDOW;
}

Vector2D CScreenshareFrame::bufferSize() const {
    return m_bufferSize;
}

wl_output_transform CScreenshareFrame::transform() const {
    return WL_OUTPUT_TRANSFORM_NORMAL;
}

const CRegion& CScreenshareFrame::damage() const {
    return m_damage;
}
