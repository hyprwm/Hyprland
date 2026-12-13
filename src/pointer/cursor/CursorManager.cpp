#include "CursorManager.hpp"
#include "CursorShape.hpp"
#include "../../Compositor.hpp"
#include "../../config/ConfigValue.hpp"
#include "../PointerManager.hpp"
#include "../../xwayland/XWayland.hpp"
#include "../../output/Monitor.hpp"
#include "../../event/EventBus.hpp"
#include "../../state/MonitorState.hpp"
#include <map>
#include <algorithm>

using namespace Pointer;
using namespace Pointer::Cursor;

UP<CCursorManager>& Pointer::Cursor::mgr() {
    static UP<CCursorManager> p = makeUnique<CCursorManager>();
    return p;
}

static int cursorAnimTimer(SP<EventLoop::CEventLoopTimer> self, void* data) {
    const auto cursorMgr = sc<CCursorManager*>(data);
    cursorMgr->tickAnimatedCursor();
    return 1;
}

static void hcLogger(enum eHyprcursorLogLevel level, char* message) {
    if (level == HC_LOG_TRACE)
        return;

    LOG(Log::DEBUG, "[hc] {}", message);
}

CCursorBuffer::CCursorBuffer(cairo_surface_t* surf, const Vector2D& size_, const Vector2D& hot_) : m_hotspot(hot_), m_stride(cairo_image_surface_get_stride(surf)) {
    size = size_;

    m_data = std::vector<uint8_t>(cairo_image_surface_get_data(surf), cairo_image_surface_get_data(surf) + (cairo_image_surface_get_height(surf) * m_stride));
}

CCursorBuffer::CCursorBuffer(const uint8_t* pixelData, const Vector2D& size_, const Vector2D& hot_) : m_hotspot(hot_), m_stride(4 * size_.x) {
    size = size_;

    m_data = std::vector<uint8_t>(pixelData, pixelData + (sc<int>(size_.y) * m_stride));
}

Aquamarine::eBufferCapability CCursorBuffer::caps() {
    return Aquamarine::eBufferCapability::BUFFER_CAPABILITY_DATAPTR;
}

Aquamarine::eBufferType CCursorBuffer::type() {
    return Aquamarine::eBufferType::BUFFER_TYPE_SHM;
}

void CCursorBuffer::update(const Hyprutils::Math::CRegion& damage) {
    ;
}

bool CCursorBuffer::isSynchronous() {
    return true;
}

bool CCursorBuffer::good() {
    return true;
}

Aquamarine::SSHMAttrs CCursorBuffer::shm() {
    Aquamarine::SSHMAttrs attrs;
    attrs.success = true;
    attrs.format  = DRM_FORMAT_ARGB8888;
    attrs.size    = size;
    attrs.stride  = m_stride;
    return attrs;
}

std::tuple<uint8_t*, uint32_t, size_t> CCursorBuffer::beginDataPtr(uint32_t flags) {
    return {m_data.data(), DRM_FORMAT_ARGB8888, m_stride};
}

void CCursorBuffer::endDataPtr() {
    ;
}

CCursorManager::CCursorManager() {
    m_hyprcursor               = makeUnique<Hyprcursor::CHyprcursorManager>(m_theme.empty() ? nullptr : m_theme.c_str(), hcLogger);
    m_xcursor                  = makeUnique<CXCursorManager>();
    static auto PUSEHYPRCURSOR = CConfigValue<Config::BOOL>("cursor:enable_hyprcursor");

    if (m_hyprcursor->valid() && *PUSEHYPRCURSOR) {
        // find default size. First, HYPRCURSOR_SIZE then default to 24
        auto const* SIZE = getenv("HYPRCURSOR_SIZE");
        if (SIZE) {
            try {
                m_size = std::stoi(SIZE);
            } catch (...) { LOG(Log::WARN, "Invalid HYPRCURSOR_SIZE value \"{}\"", SIZE); }
        }

        if (m_size <= 0) {
            LOG(Log::WARN, "HYPRCURSOR_SIZE size not set, defaulting to size 24");
            m_size = 24;
        }
    } else {
        LOG(Log::ERR, "Hyprcursor failed loading theme \"{}\", falling back to Xcursor.", m_theme);

        auto const* SIZE = getenv("XCURSOR_SIZE");
        if (SIZE) {
            try {
                m_size = std::stoi(SIZE);
            } catch (...) { LOG(Log::WARN, "Invalid XCURSOR_SIZE value \"{}\"", SIZE); }
        }

        if (m_size <= 0) {
            LOG(Log::WARN, "XCURSOR_SIZE size not set, defaulting to size 24");
            m_size = 24;
        }
    }

    // since we fallback to xcursor always load it on startup. otherwise we end up with a empty theme if hyprcursor is enabled in the config
    // and then later is disabled.
    m_xcursor->loadTheme(getenv("XCURSOR_THEME") ? getenv("XCURSOR_THEME") : "default", m_size, m_cursorScale);

    m_animationTimer = makeShared<EventLoop::CEventLoopTimer>(std::nullopt, cursorAnimTimer, this);
    EventLoop::mgr()->addTimer(m_animationTimer);

    updateTheme();

    m_listeners.monitorLayoutChanged = Event::bus()->m_events.monitor.layoutChanged.listen([this] { this->updateTheme(); });
}

CCursorManager::~CCursorManager() {
    if (m_animationTimer && EventLoop::mgr()) {
        EventLoop::mgr()->removeTimer(m_animationTimer);
        m_animationTimer.reset();
    }

    releaseStyles();
}

SP<Aquamarine::IBuffer> CCursorManager::getCursorBuffer() {
    return !m_cursorBuffers.empty() ? m_cursorBuffers.back() : nullptr;
}

void CCursorManager::setCursorSurface(SP<Desktop::View::CWLSurface> surf, const Vector2D& hotspot) {
    m_animationTimer->updateTimeout(std::nullopt);
    m_scaledShapes.clear();
    if (!surf || !surf->resource())
        Pointer::mgr()->resetCursorImage();
    else
        Pointer::mgr()->setCursorSurface(surf, hotspot);

    m_ourBufferConnected = false;
}

void CCursorManager::setCursorBuffer(SP<CCursorBuffer> buf, const Vector2D& hotspot, const float& scale) {
    m_scaledShapes.clear();
    m_cursorBuffers.emplace_back(buf);
    Pointer::mgr()->setCursorBuffer(getCursorBuffer(), hotspot, scale);
    if (m_cursorBuffers.size() > 1)
        std::erase_if(m_cursorBuffers, [this](const auto& buf) { return buf.get() == m_cursorBuffers.front().get(); });

    m_ourBufferConnected = true;
}

void CCursorManager::setAnimationTimer(const int& frame, const int& delay) {
    if (delay > 0) {
        // arm
        m_animationTimer->updateTimeout(std::chrono::milliseconds(delay));
    } else {
        // disarm
        m_animationTimer->updateTimeout(std::nullopt);
    }

    m_currentAnimationFrame = frame;
}

void CCursorManager::setCursorFromName(const std::string& name) {

    static auto PUSEHYPRCURSOR = CConfigValue<Config::BOOL>("cursor:enable_hyprcursor");
    m_lastCursorName           = name;

    auto setXCursor = [this](auto const& name) {
        float scale = std::ceil(m_cursorScale);

        auto  xcursor = m_xcursor->getShape(name, m_size, m_cursorScale);
        auto& icon    = xcursor->images.front();
        auto  buf     = makeShared<CCursorBuffer>(rc<uint8_t*>(icon.pixels.data()), icon.size, icon.hotspot);
        setCursorBuffer(buf, icon.hotspot / scale, scale);

        m_currentXcursor = xcursor;

        int delay = 0;
        int frame = 0;
        if (m_currentXcursor->images.size() > 1)
            delay = m_currentXcursor->images[frame].delay;

        setAnimationTimer(frame, delay);
    };

    if (!m_hyprcursor->valid() || !*PUSEHYPRCURSOR || !prepareHyprcursor(name))
        setXCursor(name);
    else {
        m_animationStarted   = Time::steadyNow();
        m_ourBufferConnected = true;
        publishHyprcursor();
    }
}

bool CCursorManager::prepareHyprcursor(const std::string& name) {
    std::string legacyName = name;
    std::ranges::replace(legacyName, '-', '_');
    const std::array candidates = {
        name, legacyName, std::string{"default"}, std::string{"left_ptr"}, std::string{"left-ptr"},
    };

    std::vector<SScaledShape>                shapes;
    std::map<unsigned int, SP<CCursorShape>> shapesBySize;
    for (const auto scale : m_scales) {
        const Hyprcursor::SCursorStyleInfo style{.size = sc<unsigned int>(std::round(m_size * scale))};
        auto&                              shape = shapesBySize[style.size];
        if (!shape) {
            for (const auto& candidate : candidates) {
                const auto data = m_hyprcursor->getShape(candidate.c_str(), style);
                if (data.images.empty())
                    continue;

                shape = makeShared<CCursorShape>(data);
                if (shape->valid())
                    break;
            }
        }

        if (!shape || !shape->valid()) {
            LOG(Log::ERR, "Failed to load hyprcursor shape {} at size {}", name, style.size);
            return false;
        }

        shapes.emplace_back(SScaledShape{.scale = scale, .shape = shape});
    }

    m_scaledShapes = std::move(shapes);
    return !m_scaledShapes.empty();
}

void CCursorManager::publishHyprcursor() {
    const auto                                     elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(Time::steadyNow() - m_animationStarted);
    std::optional<std::chrono::milliseconds>       nextFrame;
    std::vector<CPointerManager::SCursorImageData> images;
    images.reserve(m_scaledShapes.size());

    for (const auto& variant : m_scaledShapes) {
        const auto& frame = variant.shape->frame(variant.shape->frameAt(elapsed));
        images.emplace_back(CPointerManager::SCursorImageData{
            .pBuffer = frame.buffer,
            .hotspot = frame.hotspot / variant.scale,
            .size    = frame.buffer->size,
            .scale   = variant.scale,
        });

        const auto next = variant.shape->timeUntilNextFrame(elapsed);
        if (next && (!nextFrame || *next < *nextFrame))
            nextFrame = next;
    }

    // Keep the legacy getter representative, without owning an additional copy of every frame.
    const auto representative = std::ranges::max_element(m_scaledShapes, {}, &SScaledShape::scale);
    m_cursorBuffers           = {representative->shape->frame(representative->shape->frameAt(elapsed)).buffer};
    Pointer::mgr()->setCursorBuffers(images);
    m_animationTimer->updateTimeout(nextFrame);
}

void CCursorManager::tickAnimatedCursor() {
    if (!m_ourBufferConnected || Pointer::mgr()->currentCursorImage().pBuffer != getCursorBuffer()) {
        m_animationTimer->updateTimeout(std::nullopt);
        return;
    }

    if (!m_scaledShapes.empty()) {
        publishHyprcursor();
        return;
    }

    if (m_currentXcursor && m_currentXcursor->images.size() > 1) {
        m_currentAnimationFrame++;

        if (sc<size_t>(m_currentAnimationFrame) >= m_currentXcursor->images.size())
            m_currentAnimationFrame = 0;

        float scale = std::ceil(m_cursorScale);
        auto& icon  = m_currentXcursor->images.at(m_currentAnimationFrame);
        auto  buf   = makeShared<CCursorBuffer>(rc<uint8_t*>(icon.pixels.data()), icon.size, icon.hotspot);
        setCursorBuffer(buf, icon.hotspot / scale, scale);
        setAnimationTimer(m_currentAnimationFrame, m_currentXcursor->images[m_currentAnimationFrame].delay);
    }
}

SCursorImageData CCursorManager::dataFor(const std::string& name) {

    if (!m_hyprcursor->valid())
        return {};

    const auto IMAGES = m_hyprcursor->getShape(name.c_str(), m_currentStyleInfo);

    if (IMAGES.images.empty())
        return {};

    return IMAGES.images[0];
}

void CCursorManager::setXWaylandCursor() {
    static auto PUSEHYPRCURSOR = CConfigValue<Config::BOOL>("cursor:enable_hyprcursor");
    const auto  CURSOR         = dataFor("left_ptr");
    if (CURSOR.surface && *PUSEHYPRCURSOR)
        XWayland::xwayland()->setCursor(cairo_image_surface_get_data(CURSOR.surface), cairo_image_surface_get_stride(CURSOR.surface), {CURSOR.size, CURSOR.size},
                                        {CURSOR.hotspotX, CURSOR.hotspotY});
    else {
        auto  xcursor = m_xcursor->getShape("left_ptr", m_size, 1);
        auto& icon    = xcursor->images.front();

        XWayland::xwayland()->setCursor(rc<uint8_t*>(icon.pixels.data()), icon.size.x * 4, icon.size, icon.hotspot);
    }
}

void CCursorManager::releaseStyles() {
    m_scaledShapes.clear();
    if (m_hyprcursor->valid()) {
        for (const auto& style : m_styles)
            m_hyprcursor->cursorSurfaceStyleDone(style);
    }
    m_styles.clear();
}

void CCursorManager::updateTheme() {
    static auto PUSEHYPRCURSOR = CConfigValue<Config::BOOL>("cursor:enable_hyprcursor");
    float       highestScale   = 1.0;
    const bool  RESTORE_CURSOR = m_ourBufferConnected && Pointer::mgr()->currentCursorImage().pBuffer == getCursorBuffer();

    releaseStyles();
    m_scales.clear();

    for (auto const& m : State::monitorState()->monitors()) {
        if (m->m_scale > highestScale)
            highestScale = m->m_scale;
        if (std::ranges::find(m_scales, m->m_scale) == m_scales.end())
            m_scales.push_back(m->m_scale);
    }

    if (m_scales.empty())
        m_scales.push_back(1.F);

    m_cursorScale = highestScale;

    if (*PUSEHYPRCURSOR) {
        m_currentStyleInfo.size = std::round(m_size * highestScale);

        // Retain the representative style for XWayland even if all outputs are below 1x.
        m_styles.push_back(m_currentStyleInfo);
        for (const auto scale : m_scales) {
            const Hyprcursor::SCursorStyleInfo style{.size = sc<unsigned int>(std::round(m_size * scale))};
            if (std::ranges::find(m_styles, style.size, &Hyprcursor::SCursorStyleInfo::size) == m_styles.end())
                m_styles.push_back(style);
        }

        if (m_hyprcursor->valid()) {
            for (const auto& style : m_styles)
                m_hyprcursor->loadThemeStyle(style);
        }
    }

    for (auto const& m : State::monitorState()->monitors()) {
        m->m_forceFullFrames = std::max(m->m_forceFullFrames, 5);
        m->scheduleFrame(Aquamarine::IOutput::AQ_SCHEDULE_CURSOR_SHAPE);
    }
    if (RESTORE_CURSOR)
        setCursorFromName(m_lastCursorName);
}

bool CCursorManager::changeTheme(const std::string& name, const int size) {
    static auto PUSEHYPRCURSOR = CConfigValue<Config::BOOL>("cursor:enable_hyprcursor");
    m_theme                    = name.empty() ? "" : name;
    m_size                     = size <= 0 ? 24 : size;
    auto xcursor_theme         = getenv("XCURSOR_THEME") ? getenv("XCURSOR_THEME") : "default";

    if (*PUSEHYPRCURSOR) {
        releaseStyles();
        auto options                 = Hyprcursor::SManagerOptions();
        options.logFn                = hcLogger;
        options.allowDefaultFallback = false;
        m_theme                      = name.empty() ? "" : name;

        m_hyprcursor = makeUnique<Hyprcursor::CHyprcursorManager>(m_theme.empty() ? nullptr : m_theme.c_str(), options);
        if (!m_hyprcursor->valid()) {
            LOG(Log::ERR, "Hyprcursor failed loading theme \"{}\", falling back to XCursor.", m_theme);
            m_xcursor->loadTheme(m_theme.empty() ? xcursor_theme : m_theme, m_size, m_cursorScale);
        }
    } else
        m_xcursor->loadTheme(m_theme.empty() ? xcursor_theme : m_theme, m_size, m_cursorScale);

    updateTheme();

    return true;
}

void CCursorManager::syncGsettings() {
    m_xcursor->syncGsettings();
}

float CCursorManager::getScaledSize() const {
    return m_size * m_cursorScale;
}
