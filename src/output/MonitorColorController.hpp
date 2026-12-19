#pragma once

#include "../desktop/DesktopTypes.hpp"

#include <cstdint>

namespace Monitor {
    class CMonitor;

    // Drives the output's HDR metadata, wide color gamut, content type and CTM from the presented fullscreen window.
    class CMonitorColorController {
      public:
        explicit CMonitorColorController(CMonitor* monitor);

        // has to run before direct scanout checks, and before the frame is committed
        void apply();

        // makes the next apply() recalculate the fullscreen settings
        void invalidate();

        // the monitor's CTM changed and has to be applied on the next apply()
        void markCTMDirty();

        bool noShaderCTM() const;

      private:
        void         applyAutoHDR(bool wantHDR, bool configuredHDR);

        CMonitor*    m_monitor = nullptr;

        PHLWINDOWREF m_previousFSWindow;
        uint64_t     m_previousFSDescId = 0;
        PHLWINDOWREF m_autoHDRWindow;
        bool         m_needsHDRupdate         = false;
        bool         m_hdrMetadataFromSurface = false;
        PHLWINDOWREF m_hdrMetadataWindow;
        bool         m_ctmUpdated  = false;
        bool         m_noShaderCTM = false; // sets drm CTM, restore needed
    };
}
