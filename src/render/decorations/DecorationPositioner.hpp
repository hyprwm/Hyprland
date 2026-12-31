#pragma once

#include <cstdint>
#include <vector>
#include <map>
#include "../../helpers/math/Math.hpp"
#include "../../desktop/DesktopTypes.hpp"
#include "../../helpers/signal/Signal.hpp"
#include "../../helpers/memory/ManagerRegistry.hpp"

namespace Event {
    class CEventBus;
}

class IHyprWindowDecoration;

enum eDecorationPositioningPolicy : uint8_t {
    DECORATION_POSITION_ABSOLUTE = 0, /* Decoration wants absolute positioning */
    DECORATION_POSITION_STICKY,       /* Decoration is stuck to some edge of a window */
};

// decorations with a higher priority sit inside the border
constexpr uint32_t DECORATION_PRIORITY_BORDER = 10000;

enum eDecorationEdges : uint8_t {
    DECORATION_EDGE_TOP    = 1 << 0,
    DECORATION_EDGE_BOTTOM = 1 << 1,
    DECORATION_EDGE_LEFT   = 1 << 2,
    DECORATION_EDGE_RIGHT  = 1 << 3
};

/*
Request the positioner to position a decoration

DECORATION_POSITION_ABSOLUTE:
    - desiredExtents has to contain the extents. Edges has to have the edges used.
    - reserved allowed
DECORATION_POSITION_STICKY:
    - one edge allowed
    - priority allowed
    - desiredExtents contains the desired extents. Any other edge than the one selected is ignored.
    - reserved is allowed
*/
struct SDecorationPositioningInfo {
    eDecorationPositioningPolicy policy   = DECORATION_POSITION_ABSOLUTE;
    uint32_t                     edges    = 0;  // enum eDecorationEdges
    uint32_t                     priority = 10; // priority, decos will be evaluated high -> low
    SBoxExtents                  desiredExtents;
    bool                         reserved = false; // if true, geometry will use reserved area
};

/*
A reply from the positioner. This may be sent multiple times, if anything changes.

DECORATION_POSITION_ABSOLUTE:
    - assignedGeometry is empty
DECORATION_POSITION_STICKY:
    - assignedGeometry is relative to the edge's center point
    - ephemeral is sent
*/
struct SDecorationPositioningReply {
    CBox assignedGeometry;
    bool ephemeral = false; // if true, means it's a result of an animation and will change soon.
};

class CWindowGeometryTest;

namespace Render {
    class CDecorationPositioner : public Core::Manager<Event::CEventBus> {
        friend class ::CWindowGeometryTest;

      public:
        CDecorationPositioner();

        Vector2D getEdgeDefinedPoint(uint32_t edges, PHLWINDOWREF pWindow);

        // called on resize, or insert/removal of a new deco
        void        onWindowUpdate(PHLWINDOW pWindow);
        void        uncacheDecoration(IHyprWindowDecoration* deco);
        SBoxExtents getWindowDecorationReserved(PHLWINDOWREF pWindow);
        SBoxExtents getWindowDecorationExtents(PHLWINDOWREF pWindow, bool inputOnly = false);
        CBox        getBoxWithIncludedDecos(PHLWINDOW pWindow);
        CBox        getLocalBoxWithIncludedDecos(PHLWINDOW pWindow);
        void        repositionDeco(IHyprWindowDecoration* deco);
        CBox        getWindowDecorationBox(IHyprWindowDecoration* deco);
        void        forceRecalcFor(PHLWINDOW pWindow);

      private:
        struct SWindowPositioningData {
            PHLWINDOWREF                pWindow;
            IHyprWindowDecoration*      pDecoration = nullptr;
            SDecorationPositioningInfo  positioningInfo;
            SDecorationPositioningReply lastReply;
            bool                        needsReposition = true;
        };

        struct SWindowData {
            Vector2D                                lastWindowSize         = {};
            SBoxExtents                             reserved               = {};
            SBoxExtents                             extents                = {};
            SBoxExtents                             decorationExtents      = {};
            SBoxExtents                             decorationInputExtents = {};
            bool                                    needsRecalc            = false;
            bool                                    needsDamageExtents     = true;
            std::vector<UP<SWindowPositioningData>> positioningDatas;
        };

        std::map<PHLWINDOWREF, SWindowData> m_windowDatas;
        bool                                m_needsSanitize = false;

        SWindowPositioningData*             getDataFor(IHyprWindowDecoration* pDecoration, PHLWINDOW pWindow);
        SBoxExtents                         computeWindowDecorationExtents(PHLWINDOWREF pWindow, bool inputOnly);
        void                                onWindowUnmap(PHLWINDOW pWindow);
        void                                onWindowMap(PHLWINDOW pWindow);
        void                                sanitizeDatas();

        struct {
            CHyprSignalListener windowClose;
            CHyprSignalListener windowOpen;
        } m_listeners;
    };

    UP<CDecorationPositioner>& decorationPositioner();
}
