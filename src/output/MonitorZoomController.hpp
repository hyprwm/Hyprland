#pragma once

#include "../helpers/math/Math.hpp"
#include "../desktop/DesktopTypes.hpp"

namespace Render {
    class CRenderContext;
}

namespace Monitor {
    class CMonitorZoomController {
      public:
        bool         m_resetCameraState     = true;
        bool         m_softwareCursorLocked = false;

        void         pinAnchor(const Vector2D& anchor);
        void         clearAnchor();

        void         applyZoomTransform(Render::CRenderContext& ctx, CBox& monbox);
        CBox         applyLastZoom(const CBox& box) const;
        bool         shouldDamageEntire(float zoomLevel);
        static float zoomFactor(float cursorZoom, float startupProgress, bool pointerOnMonitor);

      private:
        void     zoomWithDetachedCamera(Render::CRenderContext& ctx, CBox& result);
        Vector2D getAnchor(const PHLMONITORREF& monitor);

        CBox     m_camera;
        CBox     m_lastOriginalBox;
        CBox     m_lastZoomedBox;
        Vector2D m_pinnedAnchor          = {};
        float    m_lastZoomLevel         = 1.0f;
        float    m_lastRenderedZoomLevel = 1.0f;
        bool     m_padCamEdges           = true;
        bool     m_anchorPinned          = false;
    };
}
