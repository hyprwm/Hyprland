#pragma once

#include "../defines.hpp"
#include "../helpers/defer/Promise.hpp"
#include "../helpers/time/Timer.hpp"
#include "../config/values/types/IValue.hpp"
#include "PluginAPI.hpp"
#include "../permissions/DynamicPermissionManager.hpp"
#include <csetjmp>
#include <expected>
#include "../helpers/memory/ManagerRegistry.hpp"

namespace Plugins {
    class CHookSystem;
}
namespace Config {
    class IConfigManager;
}
namespace Permissions {
    class CDynamicPermissionManager;
}

class IHyprWindowDecoration;

class CPlugin {
  public:
    std::string                         m_name        = "";
    std::string                         m_description = "";
    std::string                         m_author      = "";
    std::string                         m_version     = "";

    std::string                         m_path = "";

    bool                                m_loadedWithConfig = false;

    HANDLE                              m_handle = nullptr;

    std::vector<IHyprWindowDecoration*> m_registeredDecorations;
    //std::vector<std::pair<std::string, WP<HOOK_CALLBACK_FN>>> m_registeredCallbacks;
    std::vector<std::string>                m_registeredDispatchers;
    std::vector<WP<IPC::Socket1::SCommand>> m_registeredHyprctlCommands;
    std::vector<std::string>                m_registeredAlgos;
    std::vector<WP<Config::Values::IValue>> m_registeredApiValues;
    std::vector<uint16_t>                   m_registeredWindowEffects;
    std::vector<uint16_t>                   m_registeredLayerEffects;
    std::vector<std::string>                m_registeredEvents;
};

namespace Plugins {
    class CPluginSystem : public Core::Manager<Plugins::CHookSystem, Config::IConfigManager, Permissions::CDynamicPermissionManager> {
      public:
        void                   postInit();

        SP<CPromise<CPlugin*>> loadPlugin(const std::string& path, eSpecialPidTypes pidType = SPECIAL_PID_TYPE_NONE, pid_t requesterPid = 0);
        void                   unloadPlugin(const CPlugin* plugin, bool eject = false);
        void                   unloadAllPlugins();
        void                   updateConfigPlugins(const std::vector<std::string>& plugins, bool& changed);
        CPlugin*               getPluginByPath(const std::string& path);
        CPlugin*               getPluginByHandle(HANDLE handle);
        std::vector<CPlugin*>  getAllPlugins();
        size_t                 pluginCount();
        void                   sigGetPlugins(CPlugin** data, size_t len);

        bool                   m_allowConfigVars = false;

      private:
        std::vector<UP<CPlugin>>             m_loadedPlugins;
        std::vector<std::string>             m_lastConfigPlugins;
        jmp_buf                              m_pluginFaultJumpBuf;

        std::expected<CPlugin*, std::string> loadPluginInternal(const std::string& path);
    };

    UP<CPluginSystem>& system();
}
