#include "ConfigManager.hpp"
#include "supplementary/jeremy/Jeremy.hpp"
#include "lua/ConfigManager.hpp"
#include "../debug/log/Logger.hpp"
#include "values/ConfigValues.hpp"
#include "../layout/supplementary/WorkspaceAlgoMatcher.hpp"
#include "../state/workspace/State.hpp"

#include <hyprutils/path/Path.hpp>
#include <filesystem>
#include <cstdlib>

using namespace Config;

static UP<IConfigManager> g_mgr;

//
bool Config::initConfigManager() {
    if (mgr())
        return true;

    // run this bitch
    const auto CFG_PATH = Supplementary::Jeremy::getMainConfigPath();

    if (!CFG_PATH) {
        LOG(Log::CRIT, "[cfg] Couldn't load config: {}", CFG_PATH.error());
        return false;
    }

    std::filesystem::path filePath = CFG_PATH->path;

    if (CFG_PATH->type == Supplementary::Jeremy::CONFIG_TYPE_REGULAR) {
        LOG(Log::DEBUG, "[cfg] Regular config at {}", filePath.string());
        g_mgr = makeUnique<Lua::CConfigManager>();
    } else {
        LOG(Log::DEBUG, "[cfg] Config is either explicit or special");
        g_mgr = makeUnique<Lua::CConfigManager>();
    }

    RASSERT(g_mgr, "failed to create a suitable config manager");

    // If something exit()s without going through cleanup() (e.g. libseat's forked builtin seatd),
    // static destruction would destroy us after the singletons our destructor uses.
    // Making sure they exist before registering this guarantees it runs before they're destroyed.
    Layout::Supplementary::algoMatcher();
    State::Workspace::state();
    std::atexit([] { mgr().reset(); });

    std::error_code ec;
    if (!std::filesystem::exists(filePath, ec) || ec) {
        if (ec) {
            LOG(Log::CRIT, "[cfg] Couldn't load config: {}", ec.message());
            return false;
        }

        // generate default. A special config is the safe mode recovery one.
        const bool SAFE_MODE = CFG_PATH->type == Supplementary::Jeremy::CONFIG_TYPE_SPECIAL;
        if (const auto v = g_mgr->generateDefaultConfig(filePath, SAFE_MODE); !v) {
            LOG(Log::CRIT, "[cfg] Couldn't generate default config: {}", v.error());
            return false;
        }
    }

    for (const auto& v : Values::CONFIG_VALUES) {
        v->commence();
    }

    return true;
}

UP<IConfigManager>& Config::mgr() {
    return g_mgr;
}

const char* Config::typeToString(eConfigManagerType t) {
    switch (t) {
        case CONFIG_LUA: return "lua";
        default: return "error";
    }
}
