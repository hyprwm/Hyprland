#pragma once

#include "IHID.hpp"
#include "DeviceEvents.hpp"
#include "../macros.hpp"
#include "../helpers/math/Math.hpp"

AQUAMARINE_FORWARD(IPointer);
AQUAMARINE_FORWARD(IOutput);

/*
    Base class for a pointer.
*/
class IPointer : public IHID {
  public:
    virtual uint32_t                 getCapabilities();
    virtual eHIDType                 getType();
    virtual bool                     isVirtual() const = 0;
    virtual SP<Aquamarine::IPointer> aq()              = 0;

    using SMotionEvent         = Input::SPointerMotionEvent;
    using SMotionAbsoluteEvent = Input::SPointerMotionAbsoluteEvent;
    using SButtonEvent         = Input::SPointerButtonEvent;
    using SAxisEvent           = Input::SPointerAxisEvent;
    using SSwipeBeginEvent     = Input::SSwipeBeginEvent;
    using SSwipeUpdateEvent    = Input::SSwipeUpdateEvent;
    using SSwipeEndEvent       = Input::SSwipeEndEvent;
    using SPinchBeginEvent     = Input::SPinchBeginEvent;
    using SPinchUpdateEvent    = Input::SPinchUpdateEvent;
    using SPinchEndEvent       = Input::SPinchEndEvent;
    using SHoldBeginEvent      = Input::SHoldBeginEvent;
    using SHoldEndEvent        = Input::SHoldEndEvent;

    struct {
        CSignalT<SMotionEvent>         motion;
        CSignalT<SMotionAbsoluteEvent> motionAbsolute;
        CSignalT<SButtonEvent>         button;
        CSignalT<SAxisEvent>           axis;
        CSignalT<>                     frame;

        CSignalT<SSwipeBeginEvent>     swipeBegin;
        CSignalT<SSwipeEndEvent>       swipeEnd;
        CSignalT<SSwipeUpdateEvent>    swipeUpdate;

        CSignalT<SPinchBeginEvent>     pinchBegin;
        CSignalT<SPinchEndEvent>       pinchEnd;
        CSignalT<SPinchUpdateEvent>    pinchUpdate;

        CSignalT<SHoldBeginEvent>      holdBegin;
        CSignalT<SHoldEndEvent>        holdEnd;
    } m_pointerEvents;

    bool                 m_connected    = false; // means connected to the cursor
    std::string          m_boundOutput  = "";
    bool                 m_flipX        = false; // decide to invert horizontal movement
    bool                 m_flipY        = false; // decide to invert vertical movement
    bool                 m_isTouchpad   = false;
    std::optional<float> m_scrollFactor = {};

    WP<IPointer>         m_self;

  protected:
    using IHID::IHID;
};
