#pragma once

#include "IHID.hpp"
#include "DeviceEvents.hpp"
#include "../macros.hpp"
#include "../helpers/math/Math.hpp"

AQUAMARINE_FORWARD(ITouch);

class ITouch : public IHID {
  public:
    virtual uint32_t               getCapabilities();
    virtual eHIDType               getType();
    virtual bool                   isVirtual() const = 0;
    virtual SP<Aquamarine::ITouch> aq()              = 0;

    using SDownEvent   = Input::STouchDownEvent;
    using SUpEvent     = Input::STouchUpEvent;
    using SMotionEvent = Input::STouchMotionEvent;
    using SCancelEvent = Input::STouchCancelEvent;

    struct {
        CSignalT<SDownEvent>   down;
        CSignalT<SUpEvent>     up;
        CSignalT<SMotionEvent> motion;
        CSignalT<SCancelEvent> cancel;
        CSignalT<>             frame;
    } m_touchEvents;

    std::string m_boundOutput = "";

    WP<ITouch>  m_self;

  protected:
    using IHID::IHID;
};
