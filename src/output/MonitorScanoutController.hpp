#pragma once

#include "../desktop/DesktopTypes.hpp"
#include "../helpers/signal/Signal.hpp"

#include <cstdint>

class CWLSurfaceResource;

namespace Monitor {
    class CMonitor;

    // Decides whether the output can show its solitary window directly: tearing and direct scanout.
    class CMonitorScanoutController {
      public:
        explicit CMonitorScanoutController(CMonitor* monitor);

        // the window shown alone on the output, if any. Only it can tear or be scanned out.
        PHLWINDOW solitaryWindow() const;
        // the window being scanned out directly, if any
        PHLWINDOW scanoutWindow() const;
        // the main surface of the scanout window
        SP<CWLSurfaceResource> scanoutSurface() const;
        bool                   directScanoutActive() const;
        bool                   activelyTearing() const;

        // reported by the commit coordinator
        void onScanoutCommitted(PHLWINDOW window);
        void onComposedCommitted();
        void onScanoutFailed();

        // tearing
        void detectTearingSupport();
        // a surface of the window was committed. Tears a repaint if the window is the torn solitary one.
        void onSurfaceCommit(PHLWINDOW window, SP<CWLSurfaceResource> surface, bool hadDamage);
        void onTornFrameSubmitted();
        void onFrameFailed();
        // returns whether the output should render on this frame event
        bool onFrameEvent();

        // keep in sync with socket1 output
        enum eDSBlockReason : uint16_t {
            DS_OK = 0,

            DS_BLOCK_UNKNOWN         = (1 << 0),
            DS_BLOCK_USER            = (1 << 1),
            DS_BLOCK_WINDOWED        = (1 << 2),
            DS_BLOCK_CONTENT         = (1 << 3),
            DS_BLOCK_MIRROR          = (1 << 4),
            DS_BLOCK_RECORD          = (1 << 5),
            DS_BLOCK_SW              = (1 << 6),
            DS_BLOCK_CANDIDATE       = (1 << 7),
            DS_BLOCK_SURFACE         = (1 << 8),
            DS_BLOCK_TRANSFORM       = (1 << 9),
            DS_BLOCK_DMA             = (1 << 10),
            DS_BLOCK_FAILED          = (1 << 11),
            DS_BLOCK_CM              = (1 << 12),
            DS_BLOCK_NO_SCREEN_SHARE = (1 << 13),

            DS_CHECKS_COUNT = 14,
        };

        // keep in sync with socket1 output
        enum eSolitaryCheck : uint32_t {
            SC_OK = 0,

            SC_UNKNOWN      = (1 << 0),
            SC_NOTIFICATION = (1 << 1),
            SC_LOCK         = (1 << 2),
            SC_WORKSPACE    = (1 << 3),
            SC_WINDOWED     = (1 << 4),
            SC_DND          = (1 << 5),
            SC_SPECIAL      = (1 << 6),
            SC_ALPHA        = (1 << 7),
            SC_OFFSET       = (1 << 8),
            SC_CANDIDATE    = (1 << 9),
            SC_OPAQUE       = (1 << 10),
            SC_TRANSFORM    = (1 << 11),
            SC_OVERLAYS     = (1 << 12),
            SC_FLOAT        = (1 << 13),
            SC_WORKSPACES   = (1 << 14),
            SC_SURFACES     = (1 << 15),
            SC_ERRORBAR     = (1 << 16),
            SC_FADEOUT      = (1 << 17),

            SC_CHECKS_COUNT = 18,
        };

        // keep in sync with socket1 output
        enum eTearingCheck : uint8_t {
            TC_OK = 0,

            TC_UNKNOWN   = (1 << 0),
            TC_NOT_TORN  = (1 << 1),
            TC_USER      = (1 << 2),
            TC_ZOOM      = (1 << 3),
            TC_SUPPORT   = (1 << 4),
            TC_CANDIDATE = (1 << 5),
            TC_WINDOW    = (1 << 6),
            TC_HW_CURSOR = (1 << 7),

            TC_CHECKS_COUNT = 8,
        };

        uint32_t isSolitaryBlocked(bool full = false);
        uint8_t  isTearingBlocked(bool full = false);
        bool     updateTearing();
        uint16_t isDSBlocked(bool full = false);
        bool     attemptDirectScanout();
        void     handleDSleave();
        bool     canAttemptDirectScanoutFast() const;

      private:
        void recheckSolitary();

        // for tearing
        PHLWINDOWREF m_solitaryClient;

        // for direct scanout
        PHLWINDOWREF m_lastScanout;
        bool m_directScanoutIsActive    = false; // for cleanup logic. m_lastScanout.expired() can become true before the DS cleanup if client crashes/exits while DS is active.
        bool m_scanoutNeedsCursorUpdate = false;

        struct {
            bool canTear         = false;
            bool nextRenderTorn  = false;
            bool activelyTearing = false;

            bool busy                    = false;
            bool frameScheduledWhileBusy = false;
        } m_tearingState;

        CMonitor*           m_monitor = nullptr;

        CHyprSignalListener m_windowClosedListener;
        CHyprSignalListener m_cursorMovedListener;
        CHyprSignalListener m_hardwareCursorChangedListener;

        void                onCursorMoved();
    };
}
