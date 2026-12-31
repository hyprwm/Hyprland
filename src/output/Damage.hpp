#pragma once

#include "../desktop/DesktopTypes.hpp"
#include "../helpers/math/Math.hpp"

class CWLSurfaceResource;

namespace Monitor::Damage {
    void monitor(PHLMONITOR pMonitor);
    void window(PHLWINDOW pWindow, bool forceFull = false);
    // skipFrameSchedule skips the damage entirely, as adding damage always schedules a frame
    void box(const CBox& box, bool skipFrameSchedule = false);
    void region(const CRegion& rg);
    void surface(SP<CWLSurfaceResource> pSurface, double x, double y, double scale = 1.0);
    void mirrorsWith(PHLMONITOR pMonitor, const CRegion& pRegion);
}
