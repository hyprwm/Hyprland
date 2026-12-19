#pragma once

#include "../../helpers/memory/Memory.hpp"
#include "../../helpers/memory/ManagerRegistry.hpp"
#include "../../helpers/signal/Signal.hpp"
#include "../../helpers/time/Timer.hpp"
#include "../../../protocols/cursor-shape-v1.hpp"
#include "PressHistory.hpp"

#include <optional>
#include <string>

struct wl_event_source;

namespace Desktop::View {
    class CWLSurface;
}

namespace Event {
    class CEventBus;
}

namespace Pointer::Cursor {

    // Gates cursor image requests on whether the cursor should be shown (inactive timeout, hide on touch / tablet / key press,
    // cursor:invisible, input capture), and remembers the last request so it can be restored once the cursor is shown again.
    class CVisibilityController : public Core::Manager<Event::CEventBus> {
      public:
        CVisibilityController();
        ~CVisibilityController();

        struct SCursorData {
            int                                          hotspotX      = 0;
            int                                          hotspotY      = 0;
            wpCursorShapeDeviceV1Shape                   shape         = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT;
            wpCursorShapeDeviceV1Shape                   shapePrevious = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT;
            CTimer                                       switchedTimer;
            std::optional<SP<Desktop::View::CWLSurface>> surf; // a set, but null surface means the client hid the cursor
            std::string                                  name;
        };

        void                 requestSurface(SP<Desktop::View::CWLSurface> surf, int hotspotX, int hotspotY, bool force = false);
        void                 requestFromName(const std::string& name, bool force = false);

        void                 ensureRenderingMode();
        bool                 shouldRender() const;
        bool                 hiddenByCondition() const;

        const SCursorData&   lastCursorData() const;
        void                 forgetSurface(const Desktop::View::CWLSurface* surf);

        const CPressHistory& pressHistory() const;

      private:
        static int       onTicker(void* data);
        void             setHidden(bool hide);

        SCursorData      m_lastCursorData;
        CPressHistory    m_pressHistory;
        wl_event_source* m_ticker = nullptr;

        bool             m_hidden            = false;
        bool             m_hiddenByCondition = false;
        bool             m_hasSurface        = false;

        struct {
            bool hiddenOnTouch    = false;
            bool hiddenOnTablet   = false;
            bool hiddenOnTimeout  = false;
            bool hiddenOnKeyboard = false;
        } m_hiddenConditions;

        struct {
            CHyprSignalListener keyboardKey;
            CHyprSignalListener mouseMove;
            CHyprSignalListener mouseButton;
            CHyprSignalListener touchDown;
        } m_listeners;
    };

    UP<CVisibilityController>& visibility();
}
