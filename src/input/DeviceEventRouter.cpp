#include "DeviceEventRouter.hpp"
#include "InputManager.hpp"
#include "../actions/Actions.hpp"
#include "../Compositor.hpp"
#include "../config/ConfigValue.hpp"
#include "../debug/log/Logger.hpp"
#include "../devices/IPointer.hpp"
#include "../devices/ITouch.hpp"
#include "../devices/Tablet.hpp"
#include "../protocols/platform/input/IdleNotify.hpp"
#include "../protocols/platform/input/PointerGestures.hpp"
#include "../seat/SeatManager.hpp"

using namespace Input;

static void onActivityAndWakeDpms() {
    static auto PMOUSEDPMS = CConfigValue<Config::BOOL>("misc:mouse_move_enables_dpms");

    PROTO::idle->onActivity();

    if (!Core::compositor()->m_dpmsStateOn && *PMOUSEDPMS) // NOLINTNEXTLINE
        Actions::dpms(Actions::TOGGLE_ACTION_ENABLE, std::nullopt);
}

void CDeviceEventRouter::attachPointer(SP<IPointer> pointer) {
    if (!pointer)
        return;

    //
    auto listener = m_pointerListeners.emplace_back(makeShared<SPointerListener>());

    listener->pointer = pointer;

    listener->destroy = pointer->m_events.destroy.listen([this] { detachPointer(nullptr); });
    listener->motion  = pointer->m_pointerEvents.motion.listen([](const IPointer::SMotionEvent& event) {
        Input::mgr()->onMouseMoved(event);

        onActivityAndWakeDpms();
    });

    listener->motionAbsolute = pointer->m_pointerEvents.motionAbsolute.listen([](const IPointer::SMotionAbsoluteEvent& event) {
        Input::mgr()->onMouseWarp(event);

        onActivityAndWakeDpms();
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

        onActivityAndWakeDpms();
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

        onActivityAndWakeDpms();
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

void CDeviceEventRouter::attachTouch(SP<ITouch> touch) {
    if (!touch)
        return;

    //
    auto listener = m_touchListeners.emplace_back(makeShared<STouchListener>());

    listener->touch = touch;

    listener->destroy = touch->m_events.destroy.listen([this] { detachTouch(nullptr); });

    listener->down = touch->m_touchEvents.down.listen([](const ITouch::SDownEvent& event) {
        Input::mgr()->onTouchDown(event);

        onActivityAndWakeDpms();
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

void CDeviceEventRouter::attachTablet(SP<CTablet> tablet) {
    if (!tablet)
        return;

    //
    auto listener = m_tabletListeners.emplace_back(makeShared<STabletListener>());

    listener->tablet = tablet;

    listener->destroy = tablet->m_events.destroy.listen([this] { detachTablet(nullptr); });

    listener->axis = tablet->m_tabletEvents.axis.listen([](const CTablet::SAxisEvent& event) {
        Input::mgr()->onTabletAxis(event);

        if (!event.tablet->m_enabled)
            return;

        onActivityAndWakeDpms();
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

        onActivityAndWakeDpms();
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

void CDeviceEventRouter::detachPointer(SP<IPointer> pointer) {
    std::erase_if(m_pointerListeners, [pointer](const auto& e) { return e->pointer.expired() || e->pointer == pointer; });
}

void CDeviceEventRouter::detachTouch(SP<ITouch> touch) {
    std::erase_if(m_touchListeners, [touch](const auto& e) { return e->touch.expired() || e->touch == touch; });
}

void CDeviceEventRouter::detachTablet(SP<CTablet> tablet) {
    std::erase_if(m_tabletListeners, [tablet](const auto& e) { return e->tablet.expired() || e->tablet == tablet; });
}
