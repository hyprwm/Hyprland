#include "PointerManager.hpp"
#include "PointerTransformer.hpp"
#include "../Compositor.hpp"
#include "../config/ConfigValue.hpp"
#include "../config/shared/actions/ConfigActions.hpp"
#include "../config/ConfigManager.hpp"
#include "../protocols/PointerGestures.hpp"
#include "../protocols/RelativePointer.hpp"
#include "../protocols/IdleNotify.hpp"
#include "../protocols/core/Compositor.hpp"
#include "../protocols/core/Seat.hpp"
#include "../protocols/InputCapture.hpp"
#include "debug/log/Logger.hpp"
#include "../eventLoop/EventLoopManager.hpp"
#include "../render/pass/ClearPassElement.hpp"
#include "../render/pass/TexPassElement.hpp"
#include "../input/InputManager.hpp"
#include "../render/Renderer.hpp"
#include "../render/OpenGL.hpp"
#include "../desktop/state/FocusState.hpp"
#include "../seat/SeatManager.hpp"
#include "../helpers/time/Time.hpp"
#include "../helpers/Drm.hpp"
#include "../event/EventBus.hpp"
#include "../state/MonitorState.hpp"
#include <algorithm>
#include <climits>
#include <cstring>
#include <gbm.h>
#include <cairo/cairo.h>
#include <hyprutils/math/Region.hpp>
#include <hyprutils/math/Vector2D.hpp>
#include <hyprutils/utils/ScopeGuard.hpp>

using namespace Hyprutils::Utils;
using namespace Pointer;

UP<CPointerManager>& Pointer::mgr() {
    static UP<CPointerManager> p;
    return p;
}

Vector2D CPointerManager::SCursorImageData::logicalSize() const {
    return size / scale;
}

CBox CPointerManager::SCursorImageData::logicalBox(const Vector2D& pointerPos) const {
    return CBox{pointerPos - hotspot, logicalSize()};
}

Vector2D CPointerManager::SCursorImageData::outputSize(float outputScale) const {
    return (logicalSize() * outputScale).round();
}

Vector2D CPointerManager::SCursorImageData::planeSize(float outputScale, wl_output_transform transform) const {
    const auto SIZE = outputSize(outputScale);
    return transform % 2 == 1 ? Vector2D{SIZE.y, SIZE.x} : SIZE;
}

Vector2D CPointerManager::SCursorImageData::planeHotspot(float outputScale, wl_output_transform transform, const Vector2D& planeSize) const {
    const auto SIZE = transform % 2 == 1 ? Vector2D{planeSize.y, planeSize.x} : planeSize;
    return CBox{hotspot * outputScale, {0, 0}}.transform(Math::wlTransformToHyprutils(Math::invertTransform(transform)), SIZE.x, SIZE.y).pos();
}

cairo_matrix_t CPointerManager::SCursorImageData::cairoMatrix(const Vector2D& textureSize, float outputScale, wl_output_transform transform, const Vector2D& planeSize) const {
    const auto     SCALE = textureSize / outputSize(outputScale);
    const auto     SX = SCALE.x, SY = SCALE.y;
    const auto     BW = planeSize.x, BH = planeSize.y;
    cairo_matrix_t matrix = {};

    // Cairo maps plane coordinates back to the source. Match the GL projection,
    // including its rounded destination and the padding of a non-square plane.
    switch (transform) {
        case WL_OUTPUT_TRANSFORM_NORMAL:
        default: cairo_matrix_init(&matrix, SX, 0, 0, SY, 0, 0); break;
        case WL_OUTPUT_TRANSFORM_90: cairo_matrix_init(&matrix, 0, SY, -SX, 0, SX * BH, 0); break;
        case WL_OUTPUT_TRANSFORM_180: cairo_matrix_init(&matrix, -SX, 0, 0, -SY, SX * BW, SY * BH); break;
        case WL_OUTPUT_TRANSFORM_270: cairo_matrix_init(&matrix, 0, -SY, SX, 0, 0, SY * BW); break;
        case WL_OUTPUT_TRANSFORM_FLIPPED: cairo_matrix_init(&matrix, -SX, 0, 0, SY, SX * BW, 0); break;
        case WL_OUTPUT_TRANSFORM_FLIPPED_90: cairo_matrix_init(&matrix, 0, SY, SX, 0, 0, 0); break;
        case WL_OUTPUT_TRANSFORM_FLIPPED_180: cairo_matrix_init(&matrix, SX, 0, 0, -SY, 0, SY * BH); break;
        case WL_OUTPUT_TRANSFORM_FLIPPED_270: cairo_matrix_init(&matrix, 0, -SY, -SX, 0, SX * BH, SY * BW); break;
    }

    return matrix;
}

CPointerManager::CPointerManager() {
    m_hooks.monitorAdded = Event::bus()->m_events.monitor.added.listen([this](PHLMONITOR monitor) { onMonitorLayoutChange(); });

    // added fires on every (re)enable, these must only be registered once per monitor
    m_hooks.monitorNew = Event::bus()->m_events.monitor.newMon.listen([this](PHLMONITOR monitor) {
        monitor->m_events.modeChanged.listenStatic([this] { EventLoop::mgr()->doLater([this]() { onMonitorLayoutChange(); }); });
        // the hw cursor buffer is encoded for the old description
        monitor->m_events.imageDescriptionChanged.listenStatic([this] { EventLoop::mgr()->doLater([this]() { updateCursorBackend(); }); });
        monitor->m_events.disconnect.listenStatic([this] { EventLoop::mgr()->doLater([this]() { onMonitorLayoutChange(); }); });
        monitor->m_events.destroy.listenStatic([this] {
            if (Core::compositor() && !Core::compositor()->m_isShuttingDown)
                std::erase_if(m_monitorStates, [](const auto& other) { return other->monitor.expired(); });
        });
    });

    m_hooks.monitorLayoutChanged = Event::bus()->m_events.monitor.layoutChanged.listen([this] { onMonitorLayoutChange(); });

    m_hooks.monitorPreRender = Event::bus()->m_events.monitor.preCommit.listen([this](PHLMONITOR monitor) {
        auto state = stateFor(monitor);
        if (!state)
            return;

        state->cursorRendered = false;
    });
}

void CPointerManager::lockSoftwareAll() {
    for (auto const& state : m_monitorStates)
        state->softwareLocks++;

    updateCursorBackend();
}

void CPointerManager::unlockSoftwareAll() {
    for (auto const& state : m_monitorStates)
        state->softwareLocks--;

    updateCursorBackend();
}

void CPointerManager::lockSoftwareForMonitor(PHLMONITOR mon) {
    auto const state = stateFor(mon);
    state->softwareLocks++;

    if (state->softwareLocks == 1)
        updateCursorBackend();
}

void CPointerManager::unlockSoftwareForMonitor(PHLMONITOR mon) {
    auto const state = stateFor(mon);
    state->softwareLocks--;
    if (state->softwareLocks < 0) {
        state->softwareLocks = 0;
        LOG(Log::WARN, "Unlocking SW for monitor while it's not locked");
    }

    if (state->softwareLocks == 0)
        updateCursorBackend();
}

bool CPointerManager::isCursorOn(const SP<SMonitorPointerState>& state) {
    return hasCursor() && !state->box.intersection(CBox{{}, state->monitor->m_size}).empty();
}

bool CPointerManager::softwareLockedFor(PHLMONITOR mon) {
    auto const state = stateFor(mon);
    return state->softwareLocks > 0 || (state->hardwareFailed && isCursorOn(state) && Render::renderer()->shouldRenderCursor());
}

bool CPointerManager::hasVisibleHWCursor(PHLMONITOR pMonitor) {
    auto const state = stateFor(pMonitor);
    return state->softwareLocks == 0 && !state->hardwareFailed && hasCursor() && Render::renderer()->shouldRenderCursor();
}

Vector2D CPointerManager::position() {
    if (m_transformers.empty())
        return m_pointerPos;

    auto position = m_pointerPos;

    ++m_transformDepth;
    CScopeGuard guard([this] {
        if (--m_transformDepth == 0)
            applyPendingTransformerMutations();
    });

    for (const auto& transformer : m_transformers)
        position = transformer->transform(position);

    return position;
}

Vector2D CPointerManager::untransformedPosition() const {
    return m_pointerPos;
}

Vector2D CPointerManager::hotspot() {
    return m_currentCursorImage.hotspot;
}

bool CPointerManager::hasCursor() {
    return m_currentCursorImage.pBuffer || m_currentCursorImage.surface;
}

SP<CPointerManager::SMonitorPointerState> CPointerManager::stateFor(PHLMONITOR mon) {
    auto it = std::ranges::find_if(m_monitorStates, [mon](const auto& other) { return other->monitor == mon; });
    if (it == m_monitorStates.end())
        return m_monitorStates.emplace_back(makeShared<CPointerManager::SMonitorPointerState>(mon));
    return *it;
}

void CPointerManager::setCursorBuffer(SP<Aquamarine::IBuffer> buf, const Vector2D& hotspot, const float& scale) {
    damageIfSoftware();
    if (m_cursorImages.empty() && !m_currentCursorImage.surface && buf == m_currentCursorImage.pBuffer) {
        if (hotspot != m_currentCursorImage.hotspot || scale != m_currentCursorImage.scale) {
            m_currentCursorImage.hotspot = hotspot;
            m_currentCursorImage.scale   = scale;
            recheckEnteredOutputs();
            updateCursorBackend();
            damageIfSoftware();
            m_events.cursorChanged.emit();
        }

        return;
    }

    const auto texture = buf == m_currentCursorImage.pBuffer ? m_currentCursorImage.bufferTex : nullptr;
    resetCursorImage(false);

    if (buf) {
        m_currentCursorImage.size      = buf->size;
        m_currentCursorImage.pBuffer   = buf;
        m_currentCursorImage.bufferTex = texture;
    }

    m_currentCursorImage.hotspot = hotspot;
    m_currentCursorImage.scale   = scale;

    recheckEnteredOutputs();
    updateCursorBackend();
    damageIfSoftware();
    m_events.cursorChanged.emit();
}

void CPointerManager::setCursorBuffers(const std::vector<SCursorImageData>& images) {
    auto pending = images;
    for (auto& image : pending) {
        if (image.pBuffer == m_currentCursorImage.pBuffer && m_currentCursorImage.bufferTex) {
            image.bufferTex = m_currentCursorImage.bufferTex;
            continue;
        }

        const auto OLD = std::ranges::find_if(m_cursorImages, [&image](const auto& old) { return old.pBuffer == image.pBuffer && old.bufferTex; });
        if (OLD != m_cursorImages.end())
            image.bufferTex = OLD->bufferTex;
    }

    damageIfSoftware();

    if (m_currentCursorImage.surface)
        resetCursorImage(false);

    SCursorImageData representative;
    if (!pending.empty()) {
        const auto REPRESENTATIVE = std::ranges::max_element(pending, {}, &SCursorImageData::scale);
        representative            = *REPRESENTATIVE;
        pending.erase(REPRESENTATIVE);
    }

    sc<SCursorImageData&>(m_currentCursorImage) = std::move(representative);
    m_cursorImages                              = std::move(pending);

    recheckEnteredOutputs();
    updateCursorBackend();
    damageIfSoftware();
    m_events.cursorChanged.emit();
}

void CPointerManager::setCursorSurface(SP<Desktop::View::CWLSurface> surf, const Vector2D& hotspot) {
    damageIfSoftware();

    if (m_cursorImages.empty() && !m_currentCursorImage.pBuffer && surf == m_currentCursorImage.surface) {
        if (hotspot != m_currentCursorImage.hotspot || (surf && surf->resource() ? surf->resource()->m_current.scale : 1.F) != m_currentCursorImage.scale) {
            m_currentCursorImage.hotspot = hotspot;
            m_currentCursorImage.scale   = surf && surf->resource() ? surf->resource()->m_current.scale : 1.F;
            recheckEnteredOutputs();
            updateCursorBackend();
            damageIfSoftware();
            m_events.cursorChanged.emit();
        }

        return;
    }

    resetCursorImage(false);

    if (surf) {
        m_currentCursorImage.surface = surf;
        m_currentCursorImage.scale   = surf->resource()->m_current.scale;

        surf->resource()->m_pending.updated.bits.cursor = true;

        surf->resource()->map();

        m_currentCursorImage.destroySurface = surf->m_events.destroy.listen([this] { resetCursorImage(); });
        m_currentCursorImage.commitSurface  = surf->resource()->m_events.commit.listen([this] {
            damageIfSoftware();
            m_currentCursorImage.size  = m_currentCursorImage.surface->resource()->m_current.texture ? m_currentCursorImage.surface->resource()->m_current.bufferSize : Vector2D{};
            m_currentCursorImage.scale = m_currentCursorImage.surface ? m_currentCursorImage.surface->resource()->m_current.scale : 1.F;
            recheckEnteredOutputs();
            updateCursorBackend();
            damageIfSoftware();
            m_events.cursorChanged.emit();
        });

        if (surf->resource()->m_current.texture) {
            m_currentCursorImage.size = surf->resource()->m_current.bufferSize;
            surf->resource()->frame(Time::steadyNow());
        }
    }

    m_currentCursorImage.hotspot = hotspot;

    recheckEnteredOutputs();
    updateCursorBackend();
    damageIfSoftware();
    m_events.cursorChanged.emit();
}

void CPointerManager::recheckEnteredOutputs() {
    for (auto const& monitor : State::monitorState()->monitors()) {
        const auto s = stateFor(monitor);
        s->box       = getCursorBoxLogicalForMonitor(monitor);

        if (monitor->isMirror() || !monitor->m_enabled)
            continue;

        const bool overlaps = hasCursor() && s->box.overlaps(CBox{{}, monitor->m_size});

        if (!s->entered && overlaps) {
            s->entered = true;

            if (!m_currentCursorImage.surface)
                continue;

            m_currentCursorImage.surface->resource()->enter(s->monitor.lock());
            m_currentCursorImage.surface->sendScale(s->monitor->m_scale);
        } else if (s->entered && !overlaps) {
            s->entered = false;

            // if we are using hw cursors, prevent
            // the cursor from being stuck at the last point.
            if (!s->hardwareFailed &&
                (s->monitor->m_output->getBackend()->capabilities() & Aquamarine::IBackendImplementation::eBackendCapabilities::AQ_BACKEND_CAPABILITY_POINTER))
                setHWCursorBuffer(s, nullptr);

            if (!m_currentCursorImage.surface)
                continue;

            m_currentCursorImage.surface->resource()->leave(s->monitor.lock());
        }
    }
}

void CPointerManager::resetCursorImage(bool apply) {
    damageIfSoftware();
    m_cursorImages.clear();

    if (m_currentCursorImage.surface) {
        for (auto const& m : State::monitorState()->monitors()) {
            m_currentCursorImage.surface->resource()->leave(m);
        }

        m_currentCursorImage.surface->resource()->unmap();

        m_currentCursorImage.destroySurface.reset();
        m_currentCursorImage.commitSurface.reset();
        m_currentCursorImage.surface.reset();
    } else if (m_currentCursorImage.pBuffer)
        m_currentCursorImage.pBuffer = nullptr;

    if (m_currentCursorImage.bufferTex)
        m_currentCursorImage.bufferTex = nullptr;

    m_currentCursorImage.scale   = 1.F;
    m_currentCursorImage.hotspot = {0, 0};
    m_currentCursorImage.size    = {};

    for (auto const& s : m_monitorStates) {
        if (s->monitor.expired() || s->monitor->isMirror() || !s->monitor->m_enabled)
            continue;

        s->entered = false;
        s->box     = getCursorBoxLogicalForMonitor(s->monitor.lock());
    }

    if (!apply)
        return;

    for (auto const& ms : m_monitorStates) {
        if (!ms->monitor || !ms->monitor->m_enabled || !ms->monitor->m_dpmsStatus) {
            LOG(Log::TRACE, "Not updating hw cursors: disabled / dpms off display");
            continue;
        }

        if (ms->cursorFrontBuffer) {
            if (ms->monitor->m_output->getBackend()->capabilities() & Aquamarine::IBackendImplementation::eBackendCapabilities::AQ_BACKEND_CAPABILITY_POINTER)
                ms->monitor->m_output->setCursor(nullptr, {});
            ms->cursorFrontBuffer = nullptr;
        }
    }

    m_events.cursorChanged.emit();
}

void CPointerManager::updateCursorBackend() {
    const auto damageSoftwareLeftover = [](const SP<SMonitorPointerState>& state, const PHLMONITOR& m) {
        if (!state->swRendered)
            return;

        state->swRendered = false;
        m->addDamage(state->swRenderedBox.copy().expand(4).scale(m->m_scale).round());
    };

    for (auto const& m : State::monitorState()->monitors()) {
        auto state = stateFor(m);
        state->box = getCursorBoxLogicalForMonitor(m);

        if (!m->m_enabled || !m->m_dpmsStatus) {
            LOG(Log::TRACE, "Not updating hw cursors: disabled / dpms off display");
            continue;
        }

        const auto CROSSES = isCursorOn(state);

        // previous display manager might have left a cursor on the plane.
        // so clear the plane once, even if we never have set it ourselves.
        if (!state->initialPlaneCleared)
            state->initialPlaneCleared = state->cursorFrontBuffer ||
                !(m->m_output->getBackend()->capabilities() & Aquamarine::IBackendImplementation::eBackendCapabilities::AQ_BACKEND_CAPABILITY_POINTER) ||
                setHWCursorBuffer(state, nullptr);

        if (!CROSSES) {
            if (state->cursorFrontBuffer)
                setHWCursorBuffer(state, nullptr);

            damageSoftwareLeftover(state, m);
            continue;
        }

        if (state->softwareLocks > 0 || m->shouldUseSoftwareCursors() || !attemptHardwareCursor(state)) {
            LOG(Log::TRACE, "Output {} rejected hardware cursors, falling back to sw", m->m_name);
            state->hardwareFailed = true;

            if (state->hwApplied)
                setHWCursorBuffer(state, nullptr);

            state->hwApplied = false;
            continue;
        }

        state->hardwareFailed = false;
    }
}

void CPointerManager::onCursorMoved() {
    if (!hasCursor())
        return;

    bool recalc = false;

    for (auto const& m : State::monitorState()->monitors()) {
        auto state = stateFor(m);

        state->box = getCursorBoxLogicalForMonitor(state->monitor.lock());

        const auto CROSSES = !state->box.intersection(CBox{{}, m->m_size}).empty();

        if (!CROSSES && state->cursorFrontBuffer) {
            LOG(Log::TRACE, "onCursorMoved for output {}: cursor left the viewport, removing it from the backend", m->m_name);
            setHWCursorBuffer(state, nullptr);
            continue;
        } else if (CROSSES && !state->cursorFrontBuffer) {
            LOG(Log::TRACE, "onCursorMoved for output {}: cursor entered the output, but no front buffer, forcing recalc", m->m_name);
            recalc = true;
        }

        if (!state->entered)
            continue;

        CScopeGuard x([m] { m->onCursorMovedOnMonitor(); });

        if (state->hardwareFailed)
            continue;

        const auto CURSORPOS = getCursorPosForMonitor(m);
        m->m_output->moveCursor(CURSORPOS, m->shouldSkipScheduleFrameOnMouseEvent());

        state->monitor->m_scanoutNeedsCursorUpdate = true;
    }

    if (recalc)
        updateCursorBackend();
}

bool CPointerManager::attemptHardwareCursor(SP<CPointerManager::SMonitorPointerState> state) {
    auto output = state->monitor->m_output;

    if (!(output->getBackend()->capabilities() & Aquamarine::IBackendImplementation::eBackendCapabilities::AQ_BACKEND_CAPABILITY_POINTER))
        return false;

    const auto CURSORPOS = getCursorPosForMonitor(state->monitor.lock());
    state->monitor->m_output->moveCursor(CURSORPOS, state->monitor->shouldSkipScheduleFrameOnMouseEvent());

    auto texture = cursorTextureForImage(cursorImageForMonitor(state->monitor.lock()));

    if (!texture) {
        LOG(Log::TRACE, "[pointer] no texture for hw cursor -> hiding");
        setHWCursorBuffer(state, nullptr);
        return true;
    }

    auto buffer = renderHWCursorBuffer(state, texture);

    if (!buffer) {
        LOG(Log::TRACE, "[pointer] hw cursor failed rendering");
        setHWCursorBuffer(state, nullptr);
        return false;
    }

    bool success = setHWCursorBuffer(state, buffer);

    if (!success) {
        LOG(Log::TRACE, "[pointer] hw cursor failed applying, hiding");
        setHWCursorBuffer(state, nullptr);
        return false;
    } else
        state->hwApplied = true;

    return success;
}

bool CPointerManager::setHWCursorBuffer(SP<SMonitorPointerState> state, SP<Aquamarine::IBuffer> buf) {
    if (!(state->monitor->m_output->getBackend()->capabilities() & Aquamarine::IBackendImplementation::eBackendCapabilities::AQ_BACKEND_CAPABILITY_POINTER))
        return false;

    const auto HOTSPOT = transformedHotspot(state->monitor.lock());

    LOG(Log::TRACE, "[pointer] hw transformed hotspot for {}: {}", state->monitor->m_name, HOTSPOT);

    if (!state->monitor->m_output->setCursor(buf, HOTSPOT))
        return false;

    state->cursorFrontBuffer = buf;

    if (!state->monitor->shouldSkipScheduleFrameOnMouseEvent())
        state->monitor->scheduleFrame(Aquamarine::IOutput::AQ_SCHEDULE_CURSOR_SHAPE);

    state->monitor->m_scanoutNeedsCursorUpdate = true;

    return true;
}

std::optional<Vector2D> CPointerManager::hwCursorBufferSize(const Vector2D& maxSize, const std::vector<Vector2D>& supportedSizes, const Vector2D& cursorSize) {
    if (maxSize == Vector2D{} || cursorSize.x <= 0 || cursorSize.y <= 0)
        return std::nullopt;

    if (maxSize == Vector2D{-1, -1})
        return cursorSize;

    if (cursorSize.x > maxSize.x || cursorSize.y > maxSize.y)
        return std::nullopt;

    std::optional<Vector2D> best;
    for (const auto& size : supportedSizes) {
        if (size.x < cursorSize.x || size.y < cursorSize.y || size.x > maxSize.x || size.y > maxSize.y)
            continue;

        if (!best || size.x * size.y < best->x * best->y)
            best = size;
    }

    return best.value_or(maxSize);
}

SP<Aquamarine::IBuffer> CPointerManager::renderHWCursorBuffer(SP<CPointerManager::SMonitorPointerState> state, SP<Render::ITexture> texture) {
    if (Render::renderer()->context().active())
        return nullptr;

    const auto  maxSize    = state->monitor->m_output->cursorPlaneSize();
    auto const& image      = cursorImageForMonitor(state->monitor.lock());
    const auto  cursorSize = image.planeSize(state->monitor->m_scale, state->monitor->m_transform);

    static auto PCPUBUFFER = CConfigValue<Config::INTEGER>("cursor:use_cpu_buffer");

    const bool  shouldUseCpuBuffer = *PCPUBUFFER == 1 || (*PCPUBUFFER != 0 && Render::renderer()->isNvidia());

    // CPU buffers aren't color managed, and sRGB values are blinding on a PQ output
    if (shouldUseCpuBuffer && state->monitor->m_imageDescription->value().transferFunction == NColorManagement::CM_TRANSFER_FUNCTION_ST2084_PQ) {
        LOG(Log::TRACE, "CPU cursor buffers can't be used in HDR, falling back to sw");
        return nullptr;
    }

    const auto bufferSizeOpt = hwCursorBufferSize(maxSize, state->monitor->m_output->cursorPlaneSizeHints().sizes, cursorSize);
    if (!bufferSizeOpt) {
        LOG(Log::TRACE, "hardware cursor doesn't fit the plane: max size {}, current {}", maxSize, cursorSize);
        return nullptr;
    }

    const auto bufferSize = *bufferSizeOpt;

    if (!state->monitor->m_cursorSwapchain || bufferSize != state->monitor->m_cursorSwapchain->currentOptions().size ||
        shouldUseCpuBuffer != (state->monitor->m_cursorSwapchain->getAllocator()->type() != Aquamarine::AQ_ALLOCATOR_TYPE_GBM)) {

        if (!state->monitor->m_cursorSwapchain || shouldUseCpuBuffer != (state->monitor->m_cursorSwapchain->getAllocator()->type() != Aquamarine::AQ_ALLOCATOR_TYPE_GBM)) {

            auto allocator = state->monitor->m_output->getBackend()->preferredAllocator();
            if (shouldUseCpuBuffer) {
                for (const auto& a : state->monitor->m_output->getBackend()->getAllocators()) {
                    if (a->type() == Aquamarine::AQ_ALLOCATOR_TYPE_DRM_DUMB) {
                        allocator = a;
                        break;
                    }
                }
            }

            auto backend                      = state->monitor->m_output->getBackend();
            auto primary                      = backend->getPrimary();
            state->monitor->m_cursorSwapchain = Aquamarine::CSwapchain::create(allocator, primary ? primary.lock() : backend);
        }

        auto options     = state->monitor->m_cursorSwapchain->currentOptions();
        options.size     = bufferSize;
        options.length   = 2;
        options.scanout  = true;
        options.cursor   = true;
        options.multigpu = state->monitor->isMultiGPU();
        // We do not set the format (unless shm). If it's unset (DRM_FORMAT_INVALID) then the swapchain will pick for us,
        // but if it's set, we don't wanna change it.
        if (shouldUseCpuBuffer)
            options.format = DRM_FORMAT_ARGB8888;

        if (!state->monitor->m_cursorSwapchain->reconfigure(options)) {
            LOG(Log::TRACE, "Failed to reconfigure cursor swapchain");
            return nullptr;
        }
    }

    // if we already rendered the cursor, revert the swapchain to avoid rendering the cursor over
    // the current front buffer
    // this flag will be reset in the preRender hook, so when we commit this buffer to KMS
    if (state->cursorRendered)
        state->monitor->m_cursorSwapchain->rollback();

    state->cursorRendered = true;

    auto buf = state->monitor->m_cursorSwapchain->next(nullptr);
    if (!buf) {
        LOG(Log::TRACE, "Failed to acquire a buffer from the cursor swapchain");
        return nullptr;
    }

    if (shouldUseCpuBuffer) {
        // get the texture data if available.
        auto texData = texture->dataCopy();
        if (texData.empty()) {
            if (m_currentCursorImage.surface && m_currentCursorImage.surface->resource()->m_role->role() == SURFACE_ROLE_CURSOR) {
                const auto SURFACE   = m_currentCursorImage.surface->resource();
                auto&      shmBuffer = CCursorSurfaceRole::cursorPixelData(SURFACE);

                bool       flipRB = false;

                if (SURFACE->m_current.texture) {
                    LOG(Log::TRACE, "Cursor CPU surface: format {}, expecting AR24", NFormatUtils::drmFormatName(SURFACE->m_current.texture->m_drmFormat));
                    if (!SURFACE->m_current.texture->m_drmFormat)
                        SURFACE->m_current.texture->m_drmFormat = DRM_FORMAT_ARGB8888; // FIXME assumes DRM_FORMAT_ARGB8888
                    if (SURFACE->m_current.texture->m_drmFormat == DRM_FORMAT_ABGR8888) {
                        LOG(Log::TRACE, "Cursor CPU surface format AB24, will flip. WARNING: this will break on big endian!");
                        flipRB = true;
                    } else if (SURFACE->m_current.texture->m_drmFormat != DRM_FORMAT_ARGB8888) {
                        LOG(Log::TRACE, "Cursor CPU surface format rejected, falling back to sw");
                        return nullptr;
                    }
                }

                if (shmBuffer.data())
                    texData = shmBuffer;
                else {
                    texData.resize(texture->m_size.x * 4 * texture->m_size.y);
                    memset(texData.data(), 0x00, texData.size());
                }

                if (flipRB) {
                    for (size_t i = 0; i < texData.size(); i += 4) {
                        std::swap(texData[i], texData[i + 2]); // little-endian!!!!!!
                    }
                }
            } else {
                LOG(Log::TRACE, "Cannot use dumb copy on dmabuf cursor buffers");
                return nullptr;
            }
        }

        // then, we just yeet it into the dumb buffer

        const auto DMABUF      = buf->dmabuf();
        auto [data, fmt, size] = buf->beginDataPtr(0);

        auto CAIROSURFACE     = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, DMABUF.size.x, DMABUF.size.y);
        auto CAIRODATASURFACE = cairo_image_surface_create_for_data(texData.data(), CAIRO_FORMAT_ARGB32, texture->m_size.x, texture->m_size.y, texture->m_size.x * 4);

        auto CAIRO = cairo_create(CAIROSURFACE);

        cairo_set_operator(CAIRO, CAIRO_OPERATOR_SOURCE);
        cairo_set_source_rgba(CAIRO, 0, 0, 0, 0);
        cairo_rectangle(CAIRO, 0, 0, texture->m_size.x, texture->m_size.y);
        cairo_fill(CAIRO);

        const auto PATTERNPRE = cairo_pattern_create_for_surface(CAIRODATASURFACE);
        cairo_pattern_set_filter(PATTERNPRE, CAIRO_FILTER_BILINEAR);
        const auto matrixPre = image.cairoMatrix(texture->m_size, state->monitor->m_scale, state->monitor->m_transform, DMABUF.size);

        cairo_pattern_set_matrix(PATTERNPRE, &matrixPre);
        cairo_set_source(CAIRO, PATTERNPRE);
        cairo_paint(CAIRO);

        cairo_surface_flush(CAIROSURFACE);

        cairo_pattern_destroy(PATTERNPRE);

        const auto* SRC       = cairo_image_surface_get_data(CAIROSURFACE);
        const auto  SRCSTRIDE = sc<size_t>(cairo_image_surface_get_stride(CAIROSURFACE));
        const auto  DSTSTRIDE = sc<size_t>(DMABUF.strides[0]);
        const auto  HEIGHT    = sc<size_t>(cairo_image_surface_get_height(CAIROSURFACE));

        if (SRCSTRIDE == DSTSTRIDE)
            memcpy(data, SRC, HEIGHT * SRCSTRIDE);
        else {
            for (size_t y = 0; y < HEIGHT; ++y) {
                memcpy(data + (y * DSTSTRIDE), SRC + (y * SRCSTRIDE), std::min(SRCSTRIDE, DSTSTRIDE));
            }
        }

        cairo_destroy(CAIRO);
        cairo_surface_destroy(CAIROSURFACE);
        cairo_surface_destroy(CAIRODATASURFACE);

        buf->endDataPtr();

        return buf;
    }

    auto RBO = Render::renderer()->getOrCreateRenderbuffer(buf, state->monitor->m_cursorSwapchain->currentOptions().format);
    if (!RBO) {
        LOG(Log::TRACE, "Failed to create cursor RB with format {}, mod {}", buf->dmabuf().format, buf->dmabuf().modifier);
        return nullptr;
    }

    // the cursor plane is blended after the FB is encoded into the output's colour space,
    // so tag it - otherwise a raw sRGB cursor gets reinterpreted there, blinding on PQ
    const auto FB = RBO->getFB();
    FB->setImageDescription(state->monitor->m_imageDescription);

    CRegion damageRegion = {0, 0, INT_MAX, INT_MAX};
    if (!Render::renderer()->beginFullFakeRender(state->monitor.lock(), damageRegion, FB))
        return nullptr;
    bool                      finishing = false;
    const Render::CScopeGuard cleanup([&] {
        if (!finishing)
            Render::renderer()->abortRender();
    });
    auto&                     ctx = Render::renderer()->context();
    ctx.m_data.fbSize             = FB->m_size;
    Render::renderer()->setProjectionType(ctx, Render::RPT_FB);
    ctx.m_data.transformDamage = true;
    Render::renderer()->startRenderPass(ctx);
    Render::renderer()->draw(ctx, CClearPassElement::SClearData{{0.F, 0.F, 0.F, 0.F}});

    CBox xbox = {{}, image.outputSize(state->monitor->m_scale)};
    LOG(Log::TRACE, "[pointer] monitor: {}, size: {}, hw buf: {}, scale: {:.2f}, monscale: {:.2f}, xbox: {}", state->monitor->m_name, image.size, cursorSize, image.scale,
        state->monitor->m_scale, xbox.size());

    Render::renderer()->draw(ctx, CTexPassElement::SRenderData{.tex = texture, .box = xbox}, damageRegion);

    finishing = true;
    Render::renderer()->endRender();

    // a nested backend hands the buffer to its host right away, which samples it only once.
    // without submitting, the host finds no fence to wait on and is left with the previous image.
    if (state->monitor->m_output->getBackend()->type() == Aquamarine::AQ_BACKEND_WAYLAND)
        Render::renderer()->submitImplicitSync();

    return buf;
}

void CPointerManager::renderSoftwareCursorsFor(Render::CRenderContext& ctx, PHLMONITOR pMonitor, const Time::steady_tp& now, CRegion& damage, std::optional<Vector2D> overridePos,
                                               bool screencopy, bool forceRender) {
    if (!hasCursor())
        return;

    auto state = stateFor(pMonitor);

    if (!state->hardwareFailed && state->softwareLocks == 0 && !screencopy) {
        if (m_currentCursorImage.surface && !ctx.m_blockSurfaceFeedback)
            m_currentCursorImage.surface->resource()->frame(now);
        return;
    }

    // don't render cursor on screencopy if using sw cursors
    // otherwise we draw the cursor again for screencopy when using sw cursors
    // unless this is toplevel capture and we *actually* have to force render cursors
    if (screencopy && !forceRender && (state->hardwareFailed || state->softwareLocks != 0))
        return;

    auto& image = cursorImageForMonitor(pMonitor);
    auto  box   = overridePos ? image.logicalBox(*overridePos) : state->box.copy();

    if (box.intersection(CBox{{}, {pMonitor->m_size}}).empty())
        return;

    auto texture = cursorTextureForImage(image);
    if (!texture)
        return;

    const auto logicalBox = box.copy();

    box.scale(pMonitor->m_scale);
    box.x = std::round(box.x);
    box.y = std::round(box.y);

    CTexPassElement::SRenderData data;
    data.tex = texture;
    data.box = box.round();

    Render::IHyprRenderer::addPassElement(ctx, makeUnique<CTexPassElement>(std::move(data)));

    // to erase the leftover in updateCursorBackend()
    if (!screencopy) {
        state->swRendered    = true;
        state->swRenderedBox = logicalBox;
    }

    if (m_currentCursorImage.surface && !ctx.m_blockSurfaceFeedback)
        m_currentCursorImage.surface->resource()->frame(now);
}

Vector2D CPointerManager::getCursorPosForMonitor(PHLMONITOR pMonitor) {
    return CBox{m_pointerPos - pMonitor->m_position, {0, 0}}
               .transform(Math::wlTransformToHyprutils(Math::invertTransform(pMonitor->m_transform)), pMonitor->m_transformedSize.x / pMonitor->m_scale,
                          pMonitor->m_transformedSize.y / pMonitor->m_scale)
               .pos() *
        pMonitor->m_scale;
}

Vector2D CPointerManager::transformedHotspot(PHLMONITOR pMonitor) {
    if (!pMonitor->m_cursorSwapchain)
        return {}; // doesn't matter, we have no hw cursor, and this is only for hw cursors

    return cursorImageForMonitor(pMonitor).planeHotspot(pMonitor->m_scale, pMonitor->m_transform, pMonitor->m_cursorSwapchain->currentOptions().size);
}

CBox CPointerManager::getCursorBoxLogicalForMonitor(PHLMONITOR pMonitor) {
    return cursorImageForMonitor(pMonitor).logicalBox(m_pointerPos - pMonitor->m_position);
}

CBox CPointerManager::getCursorBoxGlobal() {
    return m_currentCursorImage.logicalBox(m_pointerPos);
}

Vector2D CPointerManager::closestValid(const Vector2D& pos) {
    static auto PADDING = CConfigValue<Config::INTEGER>("cursor:hotspot_padding");

    auto        CURSOR_PADDING = std::clamp(sc<int>(*PADDING), 0, 100);
    CBox        hotBox         = {{pos.x - CURSOR_PADDING, pos.y - CURSOR_PADDING}, {2 * CURSOR_PADDING, 2 * CURSOR_PADDING}};

    //
    auto INSIDE_LAYOUT = [this](const CBox& box) -> bool {
        for (auto const& b : m_currentMonitorLayout.monitorBoxes) {
            if (box.inside(b))
                return true;
        }
        return false;
    };

    auto INSIDE_LAYOUT_COORD = [this](const Vector2D& vec) -> bool {
        for (auto const& b : m_currentMonitorLayout.monitorBoxes) {
            if (b.containsPoint(vec))
                return true;
        }
        return false;
    };

    auto NEAREST_LAYOUT = [this](const Vector2D& vec) -> Vector2D {
        Vector2D leader;
        float    distanceSq = __FLT_MAX__;

        for (auto const& b : m_currentMonitorLayout.monitorBoxes) {
            auto p      = b.closestPoint(vec);
            auto distSq = p.distanceSq(vec);

            if (distSq < distanceSq) {
                leader     = p;
                distanceSq = distSq;
            }
        }

        if (distanceSq > 1337.69420e+20F)
            return {0, 0}; // ???

        return leader;
    };

    if (INSIDE_LAYOUT(hotBox))
        return pos;

    Vector2D leader = NEAREST_LAYOUT(pos);

    hotBox.x = leader.x - CURSOR_PADDING;
    hotBox.y = leader.y - CURSOR_PADDING;

    // push the hotbox around so that it fits in the layout

    if (!INSIDE_LAYOUT_COORD(hotBox.middle() + Vector2D{CURSOR_PADDING, CURSOR_PADDING})) {
        auto delta = NEAREST_LAYOUT(hotBox.middle() + Vector2D{CURSOR_PADDING, CURSOR_PADDING}) - (hotBox.middle() + Vector2D{CURSOR_PADDING, CURSOR_PADDING});
        hotBox.translate(delta);
    }

    if (!INSIDE_LAYOUT_COORD(hotBox.middle() - Vector2D{CURSOR_PADDING, CURSOR_PADDING})) {
        auto delta = NEAREST_LAYOUT(hotBox.middle() - Vector2D{CURSOR_PADDING, CURSOR_PADDING}) - (hotBox.middle() - Vector2D{CURSOR_PADDING, CURSOR_PADDING});
        hotBox.translate(delta);
    }

    if (!INSIDE_LAYOUT_COORD(hotBox.middle() + Vector2D{CURSOR_PADDING, -CURSOR_PADDING})) {
        auto delta = NEAREST_LAYOUT(hotBox.middle() + Vector2D{CURSOR_PADDING, -CURSOR_PADDING}) - (hotBox.middle() + Vector2D{CURSOR_PADDING, -CURSOR_PADDING});
        hotBox.translate(delta);
    }

    if (!INSIDE_LAYOUT_COORD(hotBox.middle() + Vector2D{-CURSOR_PADDING, CURSOR_PADDING})) {
        auto delta = NEAREST_LAYOUT(hotBox.middle() + Vector2D{-CURSOR_PADDING, CURSOR_PADDING}) - (hotBox.middle() + Vector2D{-CURSOR_PADDING, CURSOR_PADDING});
        hotBox.translate(delta);
    }

    return hotBox.middle();
}

void CPointerManager::damageIfSoftware() {
    for (auto const& mw : m_monitorStates) {
        auto monitor = mw->monitor.lock();
        if (!monitor || !monitor->m_output || monitor->isMirror())
            continue;

        auto usesSoftwareCursor = (mw->softwareLocks > 0 || mw->hardwareFailed || monitor->shouldUseSoftwareCursors());
        if (!usesSoftwareCursor)
            continue;

        auto b               = cursorImageForMonitor(monitor).logicalBox(m_pointerPos).expand(4);
        auto shouldAddDamage = !monitor->shouldSkipScheduleFrameOnMouseEvent() && b.overlaps(monitor->logicalBox());
        if (!shouldAddDamage)
            continue;

        CBox damageBox = b.copy().translate(-monitor->m_position).scale(monitor->m_scale).round();
        monitor->addDamage(damageBox);
    }
}

void CPointerManager::warpTo(const Vector2D& logical) {
    damageIfSoftware();

    m_pointerPos = closestValid(logical);

    if (!Input::mgr()->isLocked()) {
        recheckEnteredOutputs();
        onCursorMoved();
    }

    damageIfSoftware();
}

void CPointerManager::move(const Vector2D& deltaLogical) {
    const auto oldPos = m_pointerPos;
    auto       newPos = oldPos + Vector2D{std::isnan(deltaLogical.x) ? 0.0 : deltaLogical.x, std::isnan(deltaLogical.y) ? 0.0 : deltaLogical.y};

    if (!Input::mgr()->isLocked())
        PROTO::inputCapture->motion(newPos, deltaLogical);

    if (PROTO::inputCapture->isCaptured())
        return;

    warpTo(newPos);
}

void CPointerManager::warpAbsolute(Vector2D abs, SP<IHID> dev, WP<Aquamarine::IOutput> output) {
    if (!dev || State::monitorState()->monitors().empty())
        return;

    if (!std::isnan(abs.x))
        abs.x = std::clamp(abs.x, 0.0, 1.0);
    if (!std::isnan(abs.y))
        abs.y = std::clamp(abs.y, 0.0, 1.0);

    // find x and y size of the entire space
    const auto& MONITORS = State::monitorState()->monitors();
    Vector2D    topLeft = MONITORS.at(0)->m_position, bottomRight = MONITORS.at(0)->m_position + MONITORS.at(0)->m_size;
    for (size_t i = 1; i < MONITORS.size(); ++i) {
        const auto EXTENT = MONITORS[i]->logicalBox().extent();
        const auto POS    = MONITORS[i]->logicalBox().pos();
        if (EXTENT.x > bottomRight.x)
            bottomRight.x = EXTENT.x;
        if (EXTENT.y > bottomRight.y)
            bottomRight.y = EXTENT.y;
        if (POS.x < topLeft.x)
            topLeft.x = POS.x;
        if (POS.y < topLeft.y)
            topLeft.y = POS.y;
    }
    CBox                mappedArea           = {topLeft, bottomRight - topLeft};
    wl_output_transform coordinateTransform  = WL_OUTPUT_TRANSFORM_NORMAL;
    bool                mappedToSourceOutput = false;

    auto                outputMappedArea = [&mappedArea](const std::string& output) {
        if (output == "current") {
            if (const auto PLASTMONITOR = Desktop::focusState()->monitor(); PLASTMONITOR)
                return PLASTMONITOR->logicalBox();
        } else if (const auto PMONITOR = State::monitorState()->query().relativeTo(Desktop::focusState()->monitor()).configString(output).run(); PMONITOR)
            return PMONITOR->logicalBox();
        return mappedArea;
    };

    switch (dev->getType()) {
        case HID_TYPE_TABLET: {
            CTablet* TAB = rc<CTablet*>(dev.get());
            if (!TAB->m_boundOutput.empty()) {
                mappedArea = outputMappedArea(TAB->m_boundOutput);
                mappedArea.translate(TAB->m_boundBox.pos());
            } else if (TAB->m_absolutePos) {
                mappedArea.x = TAB->m_boundBox.x;
                mappedArea.y = TAB->m_boundBox.y;
            } else
                mappedArea.translate(TAB->m_boundBox.pos());

            if (!TAB->m_boundBox.empty()) {
                mappedArea.w = TAB->m_boundBox.w;
                mappedArea.h = TAB->m_boundBox.h;
            }
            break;
        }
        case HID_TYPE_TOUCH: {
            ITouch* TOUCH = rc<ITouch*>(dev.get());
            if (!TOUCH->m_boundOutput.empty())
                mappedArea = outputMappedArea(TOUCH->m_boundOutput);
            break;
        }
        case HID_TYPE_POINTER: {
            IPointer* POINTER = rc<IPointer*>(dev.get());
            if (!POINTER->m_boundOutput.empty())
                mappedArea = outputMappedArea(POINTER->m_boundOutput);
            break;
        }
        default: break;
    }

    if (const auto SOURCEOUTPUT = output.lock(); SOURCEOUTPUT) {
        for (const auto& MONITOR : MONITORS) {
            if (MONITOR->m_output != SOURCEOUTPUT)
                continue;

            mappedArea           = MONITOR->logicalBox();
            coordinateTransform  = MONITOR->m_transform;
            mappedToSourceOutput = true;
            break;
        }
    }

    damageIfSoftware();

    if (std::isnan(abs.x) || std::isnan(abs.y)) {
        m_pointerPos.x = std::isnan(abs.x) ? m_pointerPos.x : mappedArea.x + mappedArea.w * abs.x;
        m_pointerPos.y = std::isnan(abs.y) ? m_pointerPos.y : mappedArea.y + mappedArea.h * abs.y;
    } else {
        const auto MAPPED = Math::mapNormalizedToBox(abs, mappedArea, coordinateTransform);
        m_pointerPos      = mappedToSourceOutput ? mappedArea.closestPoint(MAPPED) : MAPPED;
    }

    onCursorMoved();
    recheckEnteredOutputs();

    damageIfSoftware();
}

void CPointerManager::onMonitorLayoutChange() {
    m_currentMonitorLayout.monitorBoxes.clear();
    for (auto const& m : State::monitorState()->monitors()) {
        if (m->isMirror() || !m->m_enabled || !m->m_output)
            continue;

        m_currentMonitorLayout.monitorBoxes.emplace_back(m->m_position, m->m_size);
    }

    damageIfSoftware();

    m_pointerPos = closestValid(m_pointerPos);
    updateCursorBackend();
    recheckEnteredOutputs();

    damageIfSoftware();
}

const CPointerManager::SCursorImage& CPointerManager::currentCursorImage() {
    return m_currentCursorImage;
}

SP<Render::ITexture> CPointerManager::getCurrentCursorTexture() {
    return cursorTextureForImage(m_currentCursorImage);
}

CPointerManager::SCursorImageData& CPointerManager::cursorImageForMonitor(PHLMONITOR pMonitor) {
    const auto IMAGE = std::ranges::find_if(m_cursorImages, [pMonitor](const auto& image) { return image.scale == sc<float>(pMonitor->m_scale); });
    return IMAGE == m_cursorImages.end() ? m_currentCursorImage : *IMAGE;
}

SP<Render::ITexture> CPointerManager::cursorTextureForImage(SCursorImageData& image) {
    if (image.pBuffer) {
        if (!image.bufferTex)
            image.bufferTex = Render::renderer()->createTexture(image.pBuffer, true);
        return image.bufferTex;
    }

    return m_currentCursorImage.surface ? m_currentCursorImage.surface->resource()->m_current.texture : nullptr;
}

void CPointerManager::attachPointer(SP<IPointer> pointer) {
    if (!pointer)
        return;

    static auto PMOUSEDPMS = CConfigValue<Config::BOOL>("misc:mouse_move_enables_dpms");

    //
    auto listener = m_pointerListeners.emplace_back(makeShared<SPointerListener>());

    listener->pointer = pointer;

    listener->destroy = pointer->m_events.destroy.listen([this] { detachPointer(nullptr); });
    listener->motion  = pointer->m_pointerEvents.motion.listen([](const IPointer::SMotionEvent& event) {
        Input::mgr()->onMouseMoved(event);

        PROTO::idle->onActivity();

        if (!Core::compositor()->m_dpmsStateOn && *PMOUSEDPMS) // NOLINTNEXTLINE
            Config::Actions::dpms(Config::Actions::TOGGLE_ACTION_ENABLE, std::nullopt);
    });

    listener->motionAbsolute = pointer->m_pointerEvents.motionAbsolute.listen([](const IPointer::SMotionAbsoluteEvent& event) {
        Input::mgr()->onMouseWarp(event);

        PROTO::idle->onActivity();

        if (!Core::compositor()->m_dpmsStateOn && *PMOUSEDPMS) // NOLINTNEXTLINE
            Config::Actions::dpms(Config::Actions::TOGGLE_ACTION_ENABLE, std::nullopt);
    });

    listener->button = pointer->m_pointerEvents.button.listen([weak = WP<IPointer>(pointer)](const IPointer::SButtonEvent& event) {
        Input::mgr()->onMouseButton(event, weak.lock());
        PROTO::idle->onActivity();
    });

    listener->axis  = pointer->m_pointerEvents.axis.listen([weak = WP<IPointer>(pointer)](const IPointer::SAxisEvent& event) {
        Input::mgr()->onMouseWheel(event, weak.lock());
        PROTO::idle->onActivity();
    });
    listener->frame = pointer->m_pointerEvents.frame.listen([] { Input::mgr()->onPointerFrame(); });

    listener->swipeBegin = pointer->m_pointerEvents.swipeBegin.listen([](const IPointer::SSwipeBeginEvent& event) {
        Input::mgr()->onSwipeBegin(event);

        PROTO::idle->onActivity();

        if (!Core::compositor()->m_dpmsStateOn && *PMOUSEDPMS) // NOLINTNEXTLINE
            Config::Actions::dpms(Config::Actions::TOGGLE_ACTION_ENABLE, std::nullopt);
    });

    listener->swipeEnd = pointer->m_pointerEvents.swipeEnd.listen([](const IPointer::SSwipeEndEvent& event) {
        Input::mgr()->onSwipeEnd(event);
        PROTO::idle->onActivity();
    });

    listener->swipeUpdate = pointer->m_pointerEvents.swipeUpdate.listen([](const IPointer::SSwipeUpdateEvent& event) {
        Input::mgr()->onSwipeUpdate(event);
        PROTO::idle->onActivity();
    });

    listener->pinchBegin = pointer->m_pointerEvents.pinchBegin.listen([](const IPointer::SPinchBeginEvent& event) {
        Input::mgr()->onPinchBegin(event);

        PROTO::idle->onActivity();

        if (!Core::compositor()->m_dpmsStateOn && *PMOUSEDPMS) // NOLINTNEXTLINE
            Config::Actions::dpms(Config::Actions::TOGGLE_ACTION_ENABLE, std::nullopt);
    });

    listener->pinchEnd = pointer->m_pointerEvents.pinchEnd.listen([](const IPointer::SPinchEndEvent& event) {
        Input::mgr()->onPinchEnd(event);

        PROTO::idle->onActivity();
    });

    listener->pinchUpdate = pointer->m_pointerEvents.pinchUpdate.listen([](const IPointer::SPinchUpdateEvent& event) {
        Input::mgr()->onPinchUpdate(event);

        PROTO::idle->onActivity();
    });

    listener->holdBegin = pointer->m_pointerEvents.holdBegin.listen([](const IPointer::SHoldBeginEvent& event) {
        PROTO::pointerGestures->holdBegin(event.timeMs, event.fingers);
        PROTO::idle->onActivity();
    });

    listener->holdEnd = pointer->m_pointerEvents.holdEnd.listen([](const IPointer::SHoldEndEvent& event) {
        PROTO::pointerGestures->holdEnd(event.timeMs, event.cancelled);
        PROTO::idle->onActivity();
    });

    LOG(Log::DEBUG, "Attached pointer {} to global", pointer->m_hlName);
}

void CPointerManager::attachTouch(SP<ITouch> touch) {
    if (!touch)
        return;

    static auto PMOUSEDPMS = CConfigValue<Config::BOOL>("misc:mouse_move_enables_dpms");

    //
    auto listener = m_touchListeners.emplace_back(makeShared<STouchListener>());

    listener->touch = touch;

    listener->destroy = touch->m_events.destroy.listen([this] { detachTouch(nullptr); });

    listener->down = touch->m_touchEvents.down.listen([](const ITouch::SDownEvent& event) {
        Input::mgr()->onTouchDown(event);

        PROTO::idle->onActivity();

        if (!Core::compositor()->m_dpmsStateOn && *PMOUSEDPMS) // NOLINTNEXTLINE
            Config::Actions::dpms(Config::Actions::TOGGLE_ACTION_ENABLE, std::nullopt);
    });

    listener->up = touch->m_touchEvents.up.listen([weak = WP<ITouch>(touch)](const ITouch::SUpEvent& event) {
        Input::mgr()->onTouchUp(event, weak.lock());
        PROTO::idle->onActivity();
    });

    listener->motion = touch->m_touchEvents.motion.listen([weak = WP<ITouch>(touch)](const ITouch::SMotionEvent& event) {
        Input::mgr()->onTouchMove(event, weak.lock());
        PROTO::idle->onActivity();
    });

    listener->cancel = touch->m_touchEvents.cancel.listen([weak = WP<ITouch>(touch)](const ITouch::SCancelEvent& event) { Input::mgr()->onTouchCancel(event, weak.lock()); });

    listener->frame = touch->m_touchEvents.frame.listen([] { Seat::mgr()->sendTouchFrame(); });

    LOG(Log::DEBUG, "Attached touch {} to global", touch->m_hlName);
}

void CPointerManager::attachTablet(SP<CTablet> tablet) {
    if (!tablet)
        return;

    static auto PMOUSEDPMS = CConfigValue<Config::BOOL>("misc:mouse_move_enables_dpms");

    //
    auto listener = m_tabletListeners.emplace_back(makeShared<STabletListener>());

    listener->tablet = tablet;

    listener->destroy = tablet->m_events.destroy.listen([this] { detachTablet(nullptr); });

    listener->axis = tablet->m_tabletEvents.axis.listen([](const CTablet::SAxisEvent& event) {
        Input::mgr()->onTabletAxis(event);

        if (!event.tablet->m_enabled)
            return;

        PROTO::idle->onActivity();

        if (!Core::compositor()->m_dpmsStateOn && *PMOUSEDPMS) // NOLINTNEXTLINE
            Config::Actions::dpms(Config::Actions::TOGGLE_ACTION_ENABLE, std::nullopt);
    });

    listener->proximity = tablet->m_tabletEvents.proximity.listen([](const CTablet::SProximityEvent& event) {
        Input::mgr()->onTabletProximity(event);

        if (!event.tablet->m_enabled)
            return;

        PROTO::idle->onActivity();
    });

    listener->tip = tablet->m_tabletEvents.tip.listen([](const CTablet::STipEvent& event) {
        Input::mgr()->onTabletTip(event);

        if (!event.tablet->m_enabled)
            return;

        PROTO::idle->onActivity();

        if (!Core::compositor()->m_dpmsStateOn && *PMOUSEDPMS) // NOLINTNEXTLINE
            Config::Actions::dpms(Config::Actions::TOGGLE_ACTION_ENABLE, std::nullopt);
    });

    listener->button = tablet->m_tabletEvents.button.listen([](const CTablet::SButtonEvent& event) {
        Input::mgr()->onTabletButton(event);

        if (!event.tablet->m_enabled)
            return;

        PROTO::idle->onActivity();
    });
    // clang-format on

    LOG(Log::DEBUG, "Attached tablet {} to global", tablet->m_hlName);
}

void CPointerManager::detachPointer(SP<IPointer> pointer) {
    std::erase_if(m_pointerListeners, [pointer](const auto& e) { return e->pointer.expired() || e->pointer == pointer; });
}

void CPointerManager::detachTouch(SP<ITouch> touch) {
    std::erase_if(m_touchListeners, [touch](const auto& e) { return e->touch.expired() || e->touch == touch; });
}

void CPointerManager::detachTablet(SP<CTablet> tablet) {
    std::erase_if(m_tabletListeners, [tablet](const auto& e) { return e->tablet.expired() || e->tablet == tablet; });
}

void CPointerManager::damageCursor(PHLMONITOR pMonitor, bool skipFrameSchedule) {
    for (auto const& mw : m_monitorStates) {
        if (mw->monitor != pMonitor)
            continue;

        auto b = cursorImageForMonitor(pMonitor).logicalBox(m_pointerPos).intersection(pMonitor->logicalBox());

        if (b.empty())
            return;

        Render::renderer()->damageBox(b, skipFrameSchedule);

        return;
    }
}

Vector2D CPointerManager::cursorSizeLogical() {
    return m_currentCursorImage.logicalSize();
}

void CPointerManager::addTransformer(const SP<CPointerTransformer>& transformer) {
    if (!transformer)
        return;

    if (m_transformDepth > 0) {
        m_pendingTransformerMutations.emplace_back(STransformerMutation{.transformer = transformer, .add = true});
        return;
    }

    if (std::ranges::contains(m_transformers, transformer))
        return;

    m_transformers.emplace_back(transformer);
}

void CPointerManager::removeTransformer(const SP<CPointerTransformer>& transformer) {
    if (!transformer)
        return;

    if (m_transformDepth > 0) {
        m_pendingTransformerMutations.emplace_back(STransformerMutation{.transformer = transformer});
        return;
    }

    std::erase(m_transformers, transformer);
}

bool CPointerManager::hasTransformers() const {
    return !m_transformers.empty();
}

void CPointerManager::applyPendingTransformerMutations() {
    auto mutations = std::move(m_pendingTransformerMutations);

    for (const auto& mutation : mutations) {
        if (mutation.add)
            addTransformer(mutation.transformer);
        else
            removeTransformer(mutation.transformer);
    }
}
