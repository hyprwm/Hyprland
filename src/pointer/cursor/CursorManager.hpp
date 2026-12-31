#pragma once

#include <string>
#include <algorithm>
#include <hyprcursor/hyprcursor.hpp>
#include "../../includes.hpp"
#include "../../desktop/view/WLSurface.hpp"
#include "../../helpers/math/Math.hpp"
#include "../../helpers/signal/Signal.hpp"
#include "../../helpers/memory/Memory.hpp"
#include "../../helpers/time/Time.hpp"
#include "../../macros.hpp"
#include "../../eventLoop/EventLoopManager.hpp"
#include "XCursorManager.hpp"
#include <aquamarine/buffer/Buffer.hpp>
#include "../../helpers/memory/ManagerRegistry.hpp"

namespace Config {
    class IConfigManager;
}
namespace EventLoop {
    class CEventLoopManager;
}
namespace State {
    class CMonitorStateTracker;
}
namespace Event {
    class CEventBus;
}

AQUAMARINE_FORWARD(IBuffer);

namespace Pointer::Cursor {

    class CCursorShape;

    class CCursorBuffer : public Aquamarine::IBuffer {
      public:
        CCursorBuffer(cairo_surface_t* surf, const Vector2D& size, const Vector2D& hotspot);
        CCursorBuffer(const uint8_t* pixelData, const Vector2D& size, const Vector2D& hotspot);
        ~CCursorBuffer() = default;

        virtual Aquamarine::eBufferCapability          caps();
        virtual Aquamarine::eBufferType                type();
        virtual void                                   update(const Hyprutils::Math::CRegion& damage);
        virtual bool                                   isSynchronous(); // whether the updates to this buffer are synchronous, aka happen over cpu
        virtual bool                                   good();
        virtual Aquamarine::SSHMAttrs                  shm();
        virtual std::tuple<uint8_t*, uint32_t, size_t> beginDataPtr(uint32_t flags);
        virtual void                                   endDataPtr();

      private:
        Vector2D             m_hotspot;
        std::vector<uint8_t> m_data;
        size_t               m_stride = 0;
    };

    class CCursorManager : public Core::Manager<Config::IConfigManager, EventLoop::CEventLoopManager, State::CMonitorStateTracker, Event::CEventBus> {
      public:
        CCursorManager();
        ~CCursorManager();

        SP<Aquamarine::IBuffer> getCursorBuffer();

        void                    setCursorFromName(const std::string& name);
        void                    setCursorSurface(SP<Desktop::View::CWLSurface> surf, const Vector2D& hotspot);
        void                    setCursorBuffer(SP<CCursorBuffer> buf, const Vector2D& hotspot, const float& scale);
        void                    setAnimationTimer(const int& frame, const int& delay);

        bool                    changeTheme(const std::string& name, const int size);
        void                    updateTheme();
        SCursorImageData        dataFor(const std::string& name); // for xwayland
        void                    setXWaylandCursor();
        void                    syncGsettings();

        void                    tickAnimatedCursor();

        float                   getScaledSize() const;

      private:
        struct SScaledShape {
            float            scale = 1.F;
            SP<CCursorShape> shape;
        };

        bool                                      prepareHyprcursor(const std::string& name);
        void                                      publishHyprcursor();
        void                                      releaseStyles();

        bool                                      m_ourBufferConnected = false;
        std::vector<SP<CCursorBuffer>>            m_cursorBuffers;

        UP<Hyprcursor::CHyprcursorManager>        m_hyprcursor;
        UP<CXCursorManager>                       m_xcursor;
        SP<SXCursors>                             m_currentXcursor;

        std::string                               m_lastCursorName = "left_ptr";
        std::string                               m_theme          = "";
        int                                       m_size           = 0;
        float                                     m_cursorScale    = 1.0;

        Hyprcursor::SCursorStyleInfo              m_currentStyleInfo;
        std::vector<Hyprcursor::SCursorStyleInfo> m_styles;
        std::vector<float>                        m_scales;
        std::vector<SScaledShape>                 m_scaledShapes;
        Time::steady_tp                           m_animationStarted;

        SP<EventLoop::CEventLoopTimer>            m_animationTimer;
        int                                       m_currentAnimationFrame = 0;

        struct {
            CHyprSignalListener monitorLayoutChanged;
        } m_listeners;
    };

    UP<CCursorManager>& mgr();
}
