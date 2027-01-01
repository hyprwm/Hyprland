#include "ScreenshareManager.hpp"
#include "../pointer/PointerManager.hpp"
#include "../protocols/core/Seat.hpp"
#include "../permissions/DynamicPermissionManager.hpp"
#include "../render/Renderer.hpp"
#include "../render/pass/ClearPassElement.hpp"
#include "../render/pass/TexPassElement.hpp"
#include <hyprgraphics/egl/Egl.hpp>

using namespace Hyprgraphics::Egl;
using namespace Screenshare;

CCursorshareSession::CCursorshareSession(wl_client* client, WP<CWLPointerResource> pointer) : m_client(client), m_pointer(pointer) {
    m_listeners.pointerDestroyed = m_pointer->m_events.destroyed.listen([this] { stop(); });
    m_listeners.cursorChanged    = Pointer::mgr()->m_events.cursorChanged.listen([this] {
        calculateConstraints();
        m_events.constraintsChanged.emit();

        if (m_pendingFrame.pending) {
            if (copy())
                return;

            LOG(Log::ERR, "Failed to copy cursor image for cursor share");
            if (m_pendingFrame.callback)
                m_pendingFrame.callback(RESULT_NOT_COPIED);
            m_pendingFrame.pending = false;
            return;
        }
    });

    calculateConstraints();
}

CCursorshareSession::~CCursorshareSession() {
    stop();
}

void CCursorshareSession::stop() {
    if (m_stopped)
        return;
    m_stopped = true;
    m_events.stopped.emit();
}

void CCursorshareSession::calculateConstraints() {
    const auto& cursorImage = Pointer::mgr()->currentCursorImage();
    m_constraintsChanged    = true;

    if (cursorImage.pBuffer) {
        // TODO: should cursor share have a format bit flip for RGBA?
        if (auto attrs = cursorImage.pBuffer->shm(); attrs.success && cursorImage.size.x > 0 && cursorImage.size.y > 0) {
            m_format     = attrs.format;
            m_hotspot    = cursorImage.hotspot;
            m_bufferSize = cursorImage.size;
            return;
        }
    } else if (const auto SURF = cursorImage.surface.lock(); SURF && SURF->resource()) {
        const auto& current = SURF->resource()->m_current;
        DRMFormat   fmt     = DRM_FORMAT_INVALID;

        if (current.buffer) {
            if (const auto attrs = current.buffer->dmabuf(); attrs.success)
                fmt = attrs.format;
            else if (const auto attrs = current.buffer->shm(); attrs.success)
                fmt = attrs.format;
        } else if (current.texture && current.texture->m_drmFormat != DRM_FORMAT_INVALID)
            // SHM cursor buffers are released on commit; use the uploaded texture's format.
            fmt = current.texture->m_drmFormat;

        if (fmt == DRM_FORMAT_INVALID || !getPixelFormatFromDRM(fmt))
            fmt = DRM_FORMAT_ARGB8888;
        else if (const auto alphaFmt = NFormatUtils::alphaFormat(fmt); alphaFmt != DRM_FORMAT_INVALID)
            fmt = alphaFmt;

        if (current.texture && cursorImage.size.x > 0 && cursorImage.size.y > 0) {
            m_format     = fmt;
            m_hotspot    = cursorImage.hotspot;
            m_bufferSize = cursorImage.size;
            return;
        }
    }

    // Cursor is hidden (or has no valid committed image): keep previous constraints,
    // or fall back to a 1x1 ARGB8888 placeholder so the session never advertises
    // DRM_FORMAT_INVALID / 0x0 and can render 0 alpha until a cursor is available.
    if (m_format == DRM_FORMAT_INVALID || m_bufferSize.x <= 0 || m_bufferSize.y <= 0) {
        m_format     = DRM_FORMAT_ARGB8888;
        m_bufferSize = {1, 1};
        m_hotspot    = {0, 0};
    }
}

// TODO: allow render to buffer without monitor and remove monitor param
eScreenshareError CCursorshareSession::share(PHLMONITOR monitor, SP<IHLBuffer> buffer, FSourceBoxCallback sourceBoxCallback, FScreenshareCallback callback) {
    if (m_stopped || m_pointer.expired() || m_format == DRM_FORMAT_INVALID || m_bufferSize.x <= 0 || m_bufferSize.y <= 0)
        return ERROR_STOPPED;

    if UNLIKELY (!buffer || !buffer->m_resource || !buffer->m_resource->good()) {
        LOG(Log::ERR, "Client requested sharing to an invalid buffer");
        return ERROR_NO_BUFFER;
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

    if (bufFormat != m_format) {
        LOG(Log::ERR, "Invalid format {} in {:x}", bufFormat, (uintptr_t)this);
        return ERROR_BUFFER_FORMAT;
    }

    m_pendingFrame.pending           = true;
    m_pendingFrame.monitor           = monitor;
    m_pendingFrame.buffer            = buffer;
    m_pendingFrame.sourceBoxCallback = sourceBoxCallback;
    m_pendingFrame.callback          = callback;

    // nothing changed, then delay copy until contraints changed
    if (!m_constraintsChanged)
        return ERROR_NONE;

    if (!copy()) {
        LOG(Log::ERR, "Failed to copy cursor image for cursor share");
        callback(RESULT_NOT_COPIED);
        m_pendingFrame.pending = false;
        return ERROR_UNKNOWN;
    }

    return ERROR_NONE;
}

void CCursorshareSession::render(Render::CRenderContext& ctx) {
    const auto PERM = Permissions::mgr()->clientPermissionMode(m_client, PERMISSION_TYPE_CURSOR_POS);
    const auto tex  = Pointer::mgr()->getCurrentCursorTexture();

    // TODO: implement a monitor independent render mode to buffer that does this in CHyprRenderer::begin() or something like that
    ctx.m_data.transformDamage = false;
    Render::renderer()->setViewport(0, 0, m_bufferSize.x, m_bufferSize.y);

    bool overlaps = Pointer::mgr()->getCursorBoxGlobal().overlaps(m_pendingFrame.sourceBoxCallback());
    Render::renderer()->startRenderPass(ctx);
    if (PERM != PERMISSION_RULE_ALLOW_MODE_ALLOW || !overlaps) {
        // render black when not allowed
        Render::renderer()->draw(ctx, CClearPassElement::SClearData{Colors::BLACK});
    } else if (!tex) {
        // render clear when cursor is probably hidden
        Render::renderer()->draw(ctx, CClearPassElement::SClearData{{0, 0, 0, 0}});
    } else {
        Render::renderer()->draw(ctx, CClearPassElement::SClearData{{0, 0, 0, 0}});
        // render cursor
        Render::renderer()->draw(ctx,
                                 CTexPassElement::SRenderData{
                                     .tex = tex,
                                     .box = {{}, m_bufferSize},
                                 });
    }

    ctx.m_data.blockScreenShader = true;
}

bool CCursorshareSession::copy() {
    if (Render::renderer()->context().active())
        return false;

    if (!m_pendingFrame.callback || !m_pendingFrame.monitor || !m_pendingFrame.monitor->m_enabled || !m_pendingFrame.buffer || !m_pendingFrame.sourceBoxCallback)
        return false;

    // FIXME: this doesn't really make sense but just to be safe
    m_pendingFrame.callback(RESULT_TIMESTAMP);

    if (Render::renderer()->context().active())
        return false;

    CRegion fakeDamage = {0, 0, INT16_MAX, INT16_MAX};
    if (auto attrs = m_pendingFrame.buffer->dmabuf(); attrs.success) {
        if (attrs.format != m_format) {
            LOG(Log::ERR, "Can't copy: invalid format");
            return false;
        }

        if (!Render::renderer()->beginRenderToBuffer(m_pendingFrame.monitor, fakeDamage, m_pendingFrame.buffer, true)) {
            LOG(Log::ERR, "Can't copy: failed to begin rendering to dmabuf");
            return false;
        }
        bool                      finishing = false;
        const Render::CScopeGuard cleanup([&] {
            if (!finishing)
                Render::renderer()->abortRender();
        });

        render(Render::renderer()->context());

        finishing = true;
        Render::renderer()->endRender([callback = m_pendingFrame.callback]() {
            if (callback)
                callback(RESULT_COPIED);
        });
    } else if (auto attrs = m_pendingFrame.buffer->shm(); attrs.success) {
        const auto PFORMAT = getPixelFormatFromDRM(m_format);

        if (attrs.format != m_format || !PFORMAT) {
            LOG(Log::ERR, "Can't copy: invalid format");
            return false;
        }

        auto outFB = Render::renderer()->createFB();
        outFB->alloc(m_bufferSize.x, m_bufferSize.y, m_format);

        if (!Render::renderer()->beginFullFakeRender(m_pendingFrame.monitor, fakeDamage, outFB)) {
            LOG(Log::ERR, "Can't copy: failed to begin rendering to shm");
            return false;
        }
        bool                      finishing = false;
        const Render::CScopeGuard cleanup([&] {
            if (!finishing)
                Render::renderer()->abortRender();
        });

        render(Render::renderer()->context());

        finishing = true;
        Render::renderer()->endRender();

        int glFormat = PFORMAT->glFormat;

        if (glFormat == GL_RGBA)
            glFormat = GL_BGRA_EXT;

        if (glFormat != GL_BGRA_EXT && glFormat != GL_RGB) {
            if (PFORMAT->swizzle.has_value()) {
                if (PFORMAT->swizzle == SWIZZLE_RGBA)
                    glFormat = GL_RGBA;
                else if (PFORMAT->swizzle == SWIZZLE_BGRA)
                    glFormat = GL_BGRA_EXT;
                else {
                    LOG(Log::ERR, "Copied frame via shm might be broken or color flipped");
                    glFormat = GL_RGBA;
                }
            }
        }

        if (!outFB->readPixels(m_pendingFrame.buffer, 0, 0, m_bufferSize.x, m_bufferSize.y)) {
            LOG(Log::ERR, "Can't copy: failed to read cursor pixels to shm");
            return false;
        }

        m_pendingFrame.callback(RESULT_COPIED);
    } else {
        LOG(Log::ERR, "Can't copy: invalid buffer type");
        return false;
    }

    m_pendingFrame.pending = false;
    m_constraintsChanged   = false;
    return true;
}

DRMFormat CCursorshareSession::format() const {
    return m_format;
}

Vector2D CCursorshareSession::bufferSize() const {
    return m_bufferSize;
}

Vector2D CCursorshareSession::hotspot() const {
    return m_hotspot;
}
