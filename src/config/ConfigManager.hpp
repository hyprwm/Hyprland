#pragma once

#include <string>
#include <filesystem>
#include <expected>

#include "./shared/Types.hpp"
#include "../helpers/memory/Memory.hpp"

#include "values/types/IValue.hpp"
#include "../helpers/memory/ManagerRegistry.hpp"

namespace Config {
    class CConfigWatcher;
    class CWorkspaceRuleManager;
    class CMonitorRuleManager;
    class CAnimationTreeController;
}
namespace Event {
    class CEventBus;
}
namespace EventLoop {
    class CEventLoopManager;
}
namespace Toolkit {
    class CHost;
    class CDecorationController;
}
namespace Layout::Supplementary {
    class CWorkspaceAlgoMatcher;
}
namespace State::Workspace {
    class CState;
}
namespace Input::Trackpad {
    class CTrackpadGestures;
}
namespace Keybinds {
    class CKeybindManager;
}
namespace Desktop {
    class CWindowState;
}
namespace ErrorOverlay {
    class COverlay;
}
namespace Config::Supplementary {
    class CPropRefresher;
    class CExecutor;
}
namespace Desktop::History {
    class CWindowHistoryTracker;
    class CWorkspaceHistoryTracker;
}

extern "C" {
struct lua_State;
}

namespace Config {

    using PLUGIN_LUA_FN = int (*)(lua_State*);

    struct SConfigOptionReply {
        // <type>* const*
        void* const*          dataptr   = nullptr;
        const std::type_info* type      = nullptr;
        const bool*           setByUser = nullptr;
    };

    enum eConfigManagerType : uint8_t {
        CONFIG_LUA,
    };

    const char* typeToString(eConfigManagerType t);

    // the history trackers have to listen before lua does, so lua handlers see up-to-date history
    class IConfigManager : public Core::Manager<Config::CConfigWatcher, Event::CEventBus, EventLoop::CEventLoopManager, Toolkit::CHost, Toolkit::CDecorationController,
                                                Layout::Supplementary::CWorkspaceAlgoMatcher, State::Workspace::CState, Config::CWorkspaceRuleManager, Config::CMonitorRuleManager,
                                                Config::CAnimationTreeController, Input::Trackpad::CTrackpadGestures, Keybinds::CKeybindManager, Desktop::CWindowState,
                                                ErrorOverlay::COverlay, Config::Supplementary::CPropRefresher, Config::Supplementary::CExecutor,
                                                Desktop::History::CWindowHistoryTracker, Desktop::History::CWorkspaceHistoryTracker> {
      protected:
        IConfigManager() = default;

      public:
        virtual ~IConfigManager() = default;

        // prepares the config and loads it
        void                                     postInit();

        virtual eConfigManagerType               type() = 0;

        virtual void                             init()   = 0;
        virtual void                             reload() = 0;
        virtual std::string                      verify() = 0;

        virtual int                              getDeviceInt(const std::string&, const std::string&, const std::string& fallback = "")    = 0;
        virtual float                            getDeviceFloat(const std::string&, const std::string&, const std::string& fallback = "")  = 0;
        virtual Vector2D                         getDeviceVec(const std::string&, const std::string&, const std::string& fallback = "")    = 0;
        virtual std::string                      getDeviceString(const std::string&, const std::string&, const std::string& fallback = "") = 0;
        virtual bool                             deviceConfigExplicitlySet(const std::string&, const std::string&)                         = 0;
        virtual bool                             deviceConfigExists(const std::string&)                                                    = 0;

        virtual SConfigOptionReply               getConfigValue(const std::string&) = 0;

        virtual std::string                      getMainConfigPath() = 0;
        virtual std::string                      currentConfigPath() = 0;
        virtual std::string                      getConfigString()   = 0;
        virtual const std::vector<std::string>&  getConfigPaths()    = 0;

        virtual bool                             configLoaded()      = 0;
        virtual bool                             configVerifPassed() = 0;

        virtual std::string                      getErrors() = 0;

        virtual std::expected<void, std::string> generateDefaultConfig(const std::filesystem::path&, bool safeMode = false) = 0;

        virtual void                             handlePluginLoads() = 0;

        virtual std::expected<void, std::string> registerPluginValue(void* handle, SP<Config::Values::IValue> value) = 0;
        virtual void                             onPluginUnload(void* handle)                                        = 0;

        virtual void                             warnDeprecated(std::string what, std::string why) = 0;
        virtual void                             clearDeprecations()                               = 0;
        virtual std::vector<std::string>         deprecationNotices() const                        = 0;
    };

    // returns nullptr if there is no usable config path
    UP<IConfigManager>  createConfigManager();
    bool                initConfigManager();

    UP<IConfigManager>& mgr();
};
