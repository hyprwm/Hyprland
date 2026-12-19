#pragma once

#include "../helpers/memory/Memory.hpp"
#include "../helpers/signal/Signal.hpp"

#include <vector>

class IPointer;
class ITouch;
class CTablet;

namespace Input {

    // Routes the events of pointer, touch and tablet devices into the input manager.
    class CDeviceEventRouter {
      public:
        void attachPointer(SP<IPointer> pointer);
        void attachTouch(SP<ITouch> touch);
        void attachTablet(SP<CTablet> tablet);

        void detachPointer(SP<IPointer> pointer);
        void detachTouch(SP<ITouch> touch);
        void detachTablet(SP<CTablet> tablet);

      private:
        struct SPointerListener {
            CHyprSignalListener destroy;
            CHyprSignalListener motion;
            CHyprSignalListener motionAbsolute;
            CHyprSignalListener button;
            CHyprSignalListener axis;
            CHyprSignalListener frame;

            CHyprSignalListener swipeBegin;
            CHyprSignalListener swipeEnd;
            CHyprSignalListener swipeUpdate;

            CHyprSignalListener pinchBegin;
            CHyprSignalListener pinchEnd;
            CHyprSignalListener pinchUpdate;

            CHyprSignalListener holdBegin;
            CHyprSignalListener holdEnd;

            WP<IPointer>        pointer;
        };
        std::vector<SP<SPointerListener>> m_pointerListeners;

        struct STouchListener {
            CHyprSignalListener destroy;
            CHyprSignalListener down;
            CHyprSignalListener up;
            CHyprSignalListener motion;
            CHyprSignalListener cancel;
            CHyprSignalListener frame;

            WP<ITouch>          touch;
        };
        std::vector<SP<STouchListener>> m_touchListeners;

        struct STabletListener {
            CHyprSignalListener destroy;
            CHyprSignalListener axis;
            CHyprSignalListener proximity;
            CHyprSignalListener tip;
            CHyprSignalListener button;

            WP<CTablet>         tablet;
        };
        std::vector<SP<STabletListener>> m_tabletListeners;
    };
}
