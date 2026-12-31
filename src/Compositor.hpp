#pragma once

#include <sys/resource.h>

#include <ranges>

#include "helpers/math/Direction.hpp"
#include "keybinds/Manager.hpp"
#include "sessionLock/SessionLockManager.hpp"
#include "desktop/state/FadingOutState.hpp"
#include "desktop/state/LayerState.hpp"
#include "desktop/state/OtherViewState.hpp"
#include "desktop/state/ViewState.hpp"
#include "desktop/state/WindowState.hpp"
#include "helpers/cm/ColorManagement.hpp"

#include <aquamarine/backend/Backend.hpp>
#include <aquamarine/output/Output.hpp>

class CWLSurfaceResource;

namespace Core {
    enum class eManagersInitStage : uint8_t {
        STAGE_PRIORITY,
        STAGE_NORMAL,
    };

    class CCompositor {
      public:
        CCompositor(bool onlyConfig = false);
        ~CCompositor();

        wl_display*    m_wlDisplay   = nullptr;
        wl_event_loop* m_wlEventLoop = nullptr;
        struct {
            int  fd             = -1;
            bool syncobjSupport = false;
        } m_drm;

        struct {
            int  fd             = -1;
            bool syncObjSupport = false;
        } m_drmRenderNode;

        bool                     m_initialized = false;
        bool                     m_safeMode    = false;
        bool                     m_startLocked = false;
        SP<Aquamarine::CBackend> m_aqBackend;

        std::string              m_hyprTempDataRoot = "";

        std::string              m_wlDisplaySocket   = "";
        std::string              m_instanceSignature = "";
        std::string              m_instancePath      = "";
        std::string              m_currentSplash     = "error";

        std::string              m_startLockedCommand = "";

        void                     initServer(std::string socketName, int socketFd);
        void                     startCompositor();
        void                     stopCompositor();
        void                     cleanup();
        void                     bumpNofile();
        void                     restoreNofile();
        bool                     setWatchdogFd(int fd);
        bool                     writeWatchdogFd(std::string);

        bool                     m_sessionActive          = true;
        bool                     m_dpmsStateOn            = true;
        bool                     m_isShuttingDown         = false;
        bool                     m_finalRequests          = false;
        bool                     m_desktopEnvSet          = false;
        bool                     m_wantsXwayland          = true;
        bool                     m_onlyConfigVerification = false;
        bool                     m_sdSessionTarget        = false;

        // ------------------------------------------------- //

        void                                performUserChecks();
        std::optional<unsigned int>         getVTNr();

        NColorManagement::PImageDescription getPreferredImageDescription();
        NColorManagement::PImageDescription getHDRImageDescription();
        bool                                shouldChangePreferredImageDescription();

        bool                                supportsDrmSyncobjTimeline() const;
        bool                                shouldManageSdEnv() const;
        bool                                isSessionActive() const;
        std::string                         m_explicitConfigPath;

      private:
        void                           initAllSignals();
        void                           removeAllSignals();
        void                           cleanEnvironment();
        void                           setRandomSplash();
        void                           initManagers(eManagersInitStage stage);
        void                           createLockFile();
        void                           removeLockFile();
        void                           setMallocThreshold();
        void                           openSafeModeBox();

        uint64_t                       m_hyprlandPID    = 0;
        wl_event_source*               m_critSigSource  = nullptr;
        wl_event_source*               m_hupSigSource   = nullptr;
        rlimit                         m_originalNofile = {};
        Hyprutils::OS::CFileDescriptor m_watchdogWriteFd;

        struct {
            CHyprSignalListener lock;
            CHyprSignalListener unlock;
        } m_listeners;
    };

    UP<CCompositor>& compositor();
}
