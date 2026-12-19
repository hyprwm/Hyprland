#pragma once

namespace Render {
    class CRenderContext;
}

#include "../devices/IPointer.hpp"
#include "../devices/ITouch.hpp"
#include "../devices/Tablet.hpp"
#include "../helpers/math/Math.hpp"
#include "../desktop/view/WLSurface.hpp"
#include "../desktop/DesktopTypes.hpp"
#include "../helpers/sync/SyncTimeline.hpp"
#include "../helpers/time/Time.hpp"
#include "../helpers/signal/Signal.hpp"
#include <cairo/cairo.h>
#include <tuple>
#include <vector>
#include "../helpers/memory/ManagerRegistry.hpp"

namespace Event {
    class CEventBus;
}

class IHID;
namespace Render {
    class ITexture;
}

AQUAMARINE_FORWARD(IBuffer);
AQUAMARINE_FORWARD(IOutput);

/*
    The naming here is a bit confusing.
    CPointerManager manages the _position_ and _displaying_ of the cursor,
    but the CCursorManager _only_ manages the actual image (texture) and size
    of the cursor.
*/

namespace Pointer {

    class CPointerTransformer;

    class CPointerManager : public Core::Manager<Event::CEventBus> {
      public:
        CPointerManager();

        void attachPointer(SP<IPointer> pointer);
        void attachTouch(SP<ITouch> touch);
        void attachTablet(SP<CTablet> tablet);

        void detachPointer(SP<IPointer> pointer);
        void detachTouch(SP<ITouch> touch);
        void detachTablet(SP<CTablet> tablet);

        // only clamps to the layout.
        void warpTo(const Vector2D& logical);
        void move(const Vector2D& deltaLogical);
        void warpAbsolute(Vector2D abs, SP<IHID> dev, WP<Aquamarine::IOutput> output = {});

        void setCursorBuffer(SP<Aquamarine::IBuffer> buf, const Vector2D& hotspot, const float& scale);
        void setCursorSurface(SP<Desktop::View::CWLSurface> buf, const Vector2D& hotspot);
        void resetCursorImage(bool apply = true);

        void lockSoftwareForMonitor(PHLMONITOR pMonitor);
        void unlockSoftwareForMonitor(PHLMONITOR pMonitor);
        void lockSoftwareAll();
        void unlockSoftwareAll();
        bool softwareLockedFor(PHLMONITOR pMonitor);
        bool hasVisibleHWCursor(PHLMONITOR pMonitor);

        void renderSoftwareCursorsFor(Render::CRenderContext& ctx, PHLMONITOR pMonitor, const Time::steady_tp& now, CRegion& damage /* logical */,
                                      std::optional<Vector2D> overridePos = {} /* monitor-local */, bool screencopy = false, bool forceRender = false);

        // this is needed e.g. during screensharing where
        // the software cursors aren't locked during the cursor move, but they
        // are rendered later.
        void damageCursor(PHLMONITOR pMonitor, bool skipFrameSchedule = false);

        //
        Vector2D position();
        Vector2D untransformedPosition() const;
        Vector2D hotspot();
        Vector2D cursorSizeLogical();

        void     addTransformer(const SP<CPointerTransformer>& transformer);
        void     removeTransformer(const SP<CPointerTransformer>& transformer);
        bool     hasTransformers() const;

        void     recheckEnteredOutputs();

        // returns the thing in global coords
        CBox getCursorBoxGlobal();

        struct SCursorImageData {
            SP<Aquamarine::IBuffer> pBuffer;
            SP<Render::ITexture>    bufferTex;

            Vector2D                hotspot; // logical
            Vector2D                size;    // pixels
            float                   scale = 1.F;

            Vector2D                logicalSize() const;
            CBox                    logicalBox(const Vector2D& pointerPos) const;
            Vector2D                outputSize(float outputScale) const;
            Vector2D                planeSize(float outputScale, wl_output_transform transform) const;
            Vector2D                planeHotspot(float outputScale, wl_output_transform transform, const Vector2D& planeSize) const;
            cairo_matrix_t          cairoMatrix(const Vector2D& textureSize, float outputScale, wl_output_transform transform, const Vector2D& planeSize) const;
        };

        struct SCursorImage : SCursorImageData {
            WP<Desktop::View::CWLSurface> surface;
            CHyprSignalListener           destroySurface;
            CHyprSignalListener           commitSurface;
        };

        static std::optional<Vector2D> hwCursorBufferSize(const Vector2D& maxSize, const std::vector<Vector2D>& supportedSizes, const Vector2D& cursorSize);

        // One image per output scale; the highest scale is the representative for monitor-independent APIs.
        void                 setCursorBuffers(const std::vector<SCursorImageData>& images);
        const SCursorImage&  currentCursorImage();
        SP<Render::ITexture> getCurrentCursorTexture();

        struct {
            CSignalT<> cursorChanged;
        } m_events;

      private:
        void recheckPointerPosition();
        void onMonitorLayoutChange();
        void onMonitorDisconnect();
        void updateCursorBackend();
        void onCursorMoved();
        void applyPendingTransformerMutations();
        bool hasCursor();
        void damageIfSoftware();

        // closest valid point to a given one
        Vector2D closestValid(const Vector2D& pos);

        // returns the thing in device coordinates. Is NOT offset by the hotspot, relies on set_cursor with hotspot.
        Vector2D getCursorPosForMonitor(PHLMONITOR pMonitor);
        // returns the thing in logical coordinates of the monitor
        CBox                 getCursorBoxLogicalForMonitor(PHLMONITOR pMonitor);

        Vector2D             transformedHotspot(PHLMONITOR pMonitor);
        SCursorImageData&    cursorImageForMonitor(PHLMONITOR pMonitor);
        SP<Render::ITexture> cursorTextureForImage(SCursorImageData& image);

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

        struct {
            std::vector<CBox> monitorBoxes;
        } m_currentMonitorLayout;

        SCursorImage m_currentCursorImage;
        // The representative lives only in m_currentCursorImage, including its texture cache.
        std::vector<SCursorImageData> m_cursorImages;

        Vector2D                      m_pointerPos = {0, 0};

        struct SMonitorPointerState {
            SMonitorPointerState(const PHLMONITOR& m) : monitor(m) {}
            ~SMonitorPointerState() = default;

            PHLMONITORREF           monitor;

            int                     softwareLocks  = 0;
            bool                    hardwareFailed = false;
            CBox                    box; // logical
            bool                    entered             = false;
            bool                    hwApplied           = false;
            bool                    cursorRendered      = false;
            bool                    initialPlaneCleared = false;
            bool                    swRendered          = false;
            CBox                    swRenderedBox; // logical, monitor local. valid only when swRendered

            SP<Aquamarine::IBuffer> cursorFrontBuffer;
        };

        std::vector<SP<SMonitorPointerState>> m_monitorStates;
        SP<SMonitorPointerState>              stateFor(PHLMONITOR mon);
        bool                                  isCursorOn(const SP<SMonitorPointerState>& state);
        bool                                  attemptHardwareCursor(SP<SMonitorPointerState> state);
        SP<Aquamarine::IBuffer>               renderHWCursorBuffer(SP<SMonitorPointerState> state, SP<Render::ITexture> texture);
        bool                                  setHWCursorBuffer(SP<SMonitorPointerState> state, SP<Aquamarine::IBuffer> buf);

        struct STransformerMutation {
            SP<CPointerTransformer> transformer;
            bool                    add = false;
        };

        std::vector<SP<CPointerTransformer>> m_transformers;
        std::vector<STransformerMutation>    m_pendingTransformerMutations;
        size_t                               m_transformDepth = 0;

        struct {
            CHyprSignalListener monitorAdded;
            CHyprSignalListener monitorNew;
            CHyprSignalListener monitorLayoutChanged;
            CHyprSignalListener monitorPreRender;
        } m_hooks;
    };

    UP<CPointerManager>& mgr();
}
