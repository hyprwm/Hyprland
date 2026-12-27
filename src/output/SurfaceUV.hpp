#pragma once

#include "../desktop/DesktopTypes.hpp"
#include "../helpers/math/Math.hpp"

class CWLSurfaceResource;

namespace Monitor {
    struct SSurfaceUV {
        Vector2D topLeft     = {0.0, 0.0};
        Vector2D bottomRight = {1.0, 1.0};
    };

    bool       isMisalignedFSV1(PHLWINDOW pWindow, PHLLS pLS, SP<CWLSurfaceResource> pSurface, PHLMONITOR pMonitor, const Vector2D& projSize);
    SSurfaceUV calculateSurfaceUV(PHLWINDOW pWindow, SP<CWLSurfaceResource> pSurface, PHLMONITOR pMonitor, bool main, const Vector2D& projSize, bool fixMisalignedFSV1 = false);
}
