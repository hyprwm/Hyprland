#include "CursorVisibilityController.hpp"
#include "CursorManager.hpp"
#include "../PointerManager.hpp"
#include "../../Compositor.hpp"
#include "../../config/ConfigValue.hpp"
#include "../../debug/log/Logger.hpp"
#include "../../desktop/view/WLSurface.hpp"
#include "../../event/EventBus.hpp"
#include "../../helpers/CursorShapes.hpp"
#include "../../input/InputManager.hpp"
#include "../../output/Monitor.hpp"
#include "../../protocols/platform/input/InputCapture.hpp"
#include "../../state/MonitorState.hpp"
#include "../../desktop/state/FocusState.hpp"
#include "../../core/Display.hpp"

#include <algorithm>
#include <unordered_map>

using namespace Pointer::Cursor;

UP<CVisibilityController>& Pointer::Cursor::visibility() {
    static UP<CVisibilityController> p;
    return p;
}

CVisibilityController::CVisibilityController() {
    m_listeners.keyboardKey = Event::bus()->m_events.input.keyboard.key.listen([this](IKeyboard::SKeyEvent e, Event::SCallbackInfo&) {
        if (m_hiddenConditions.hiddenOnKeyboard)
            return;

        m_hiddenConditions.hiddenOnKeyboard = true;
        ensureRenderingMode();
    });

    m_listeners.mouseMove = Event::bus()->m_events.input.mouse.move.listen([this](Vector2D pos, Event::SCallbackInfo&) {
        if (!m_hiddenConditions.hiddenOnKeyboard && m_hiddenConditions.hiddenOnTouch == Input::mgr()->m_lastInputTouch &&
            m_hiddenConditions.hiddenOnTablet == Input::mgr()->m_lastInputTablet && !m_hiddenConditions.hiddenOnTimeout)
            return;

        m_hiddenConditions.hiddenOnKeyboard = false;
        m_hiddenConditions.hiddenOnTimeout  = false;
        m_hiddenConditions.hiddenOnTouch    = Input::mgr()->m_lastInputTouch;
        m_hiddenConditions.hiddenOnTablet   = Input::mgr()->m_lastInputTablet;
        ensureRenderingMode();
    });

    m_listeners.mouseButton = Event::bus()->m_events.input.mouse.button.listen([this](IPointer::SButtonEvent e, Event::SCallbackInfo&) {
        if (e.state != WL_POINTER_BUTTON_STATE_PRESSED)
            return;

        m_pressHistory.push(Pointer::mgr()->untransformedPosition(), Input::mgr()->getClickMode() == CLICKMODE_KILL, false);
    });

    m_listeners.touchDown = Event::bus()->m_events.input.touch.down.listen([this](ITouch::SDownEvent e, Event::SCallbackInfo&) {
        auto PMONITOR = State::monitorState()->query().name(!e.device->m_boundOutput.empty() ? e.device->m_boundOutput : "").run();

        PMONITOR = PMONITOR ? PMONITOR : Desktop::focusState()->monitor();

        const auto TOUCH_COORDS = PMONITOR->m_position + (e.pos * PMONITOR->m_size);

        m_pressHistory.push(TOUCH_COORDS, Input::mgr()->getClickMode() == CLICKMODE_KILL, true);
    });

    m_ticker = wl_event_loop_add_timer(Core::display()->m_wlEventLoop, onTicker, this);
    wl_event_source_timer_update(m_ticker, 500);
}

CVisibilityController::~CVisibilityController() {
    if (m_ticker)
        wl_event_source_remove(m_ticker);
}

int CVisibilityController::onTicker(void* data) {
    const auto SELF = sc<CVisibilityController*>(data);
    SELF->ensureRenderingMode();
    wl_event_source_timer_update(SELF->m_ticker, 500);
    return 0;
}

void CVisibilityController::requestSurface(SP<Desktop::View::CWLSurface> surf, int hotspotX, int hotspotY, bool force) {
    m_hasSurface = surf && surf->resource();

    m_lastCursorData.name     = "";
    m_lastCursorData.surf     = surf;
    m_lastCursorData.hotspotX = hotspotX;
    m_lastCursorData.hotspotY = hotspotY;

    if (m_hidden && !force)
        return;

    Pointer::Cursor::mgr()->setCursorSurface(surf, {hotspotX, hotspotY});
}

void CVisibilityController::requestFromName(const std::string& name, bool force) {
    m_hasSurface = true;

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

    if (m_hidden && !force)
        return;

    Pointer::Cursor::mgr()->setCursorFromName(name);
}

void CVisibilityController::ensureRenderingMode() {
    static auto PINVISIBLE     = CConfigValue<Config::BOOL>("cursor:invisible");
    static auto PCURSORTIMEOUT = CConfigValue<Config::FLOAT>("cursor:inactive_timeout");
    static auto PHIDEONTOUCH   = CConfigValue<Config::BOOL>("cursor:hide_on_touch");
    static auto PHIDEONTABLET  = CConfigValue<Config::BOOL>("cursor:hide_on_tablet");
    static auto PHIDEONKEY     = CConfigValue<Config::BOOL>("cursor:hide_on_key_press");

    if (*PCURSORTIMEOUT <= 0)
        m_hiddenConditions.hiddenOnTimeout = false;
    if (*PHIDEONTOUCH == 0)
        m_hiddenConditions.hiddenOnTouch = false;
    if (*PHIDEONTABLET == 0)
        m_hiddenConditions.hiddenOnTablet = false;
    if (*PHIDEONKEY == 0)
        m_hiddenConditions.hiddenOnKeyboard = false;

    if (*PCURSORTIMEOUT > 0)
        m_hiddenConditions.hiddenOnTimeout = *PCURSORTIMEOUT < Input::mgr()->m_lastCursorMovement.getSeconds();

    m_hiddenByCondition = m_hiddenConditions.hiddenOnTimeout || m_hiddenConditions.hiddenOnTouch || m_hiddenConditions.hiddenOnTablet || m_hiddenConditions.hiddenOnKeyboard;

    const bool HIDE = m_hiddenByCondition || (*PINVISIBLE != 0) || PROTO::inputCapture->isCaptured();

    if (HIDE == m_hidden)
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

    setHidden(HIDE);
}

void CVisibilityController::setHidden(bool hide) {

    if (hide == m_hidden)
        return;

    m_hidden = hide;

    if (hide) {
        Pointer::mgr()->resetCursorImage();
        return;
    }

    if (m_lastCursorData.surf.has_value())
        requestSurface(m_lastCursorData.surf.value(), m_lastCursorData.hotspotX, m_lastCursorData.hotspotY, true);
    else if (!m_lastCursorData.name.empty())
        requestFromName(m_lastCursorData.name, true);
    else
        requestFromName("left_ptr", true);
}

bool CVisibilityController::shouldRender() const {
    return !m_hidden && m_hasSurface;
}

bool CVisibilityController::hiddenByCondition() const {
    return m_hiddenByCondition;
}

const CPressHistory& CVisibilityController::pressHistory() const {
    return m_pressHistory;
}

const CVisibilityController::SCursorData& CVisibilityController::lastCursorData() const {
    return m_lastCursorData;
}

void CVisibilityController::forgetSurface(const Desktop::View::CWLSurface* surf) {
    if (m_lastCursorData.surf && m_lastCursorData.surf->get() == surf)
        m_lastCursorData.surf.reset();
}
