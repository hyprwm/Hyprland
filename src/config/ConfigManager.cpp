#include "ConfigManager.hpp"
#include "supplementary/jeremy/Jeremy.hpp"
#include "lua/ConfigManager.hpp"
#include "../debug/log/Logger.hpp"
#include "values/ConfigValues.hpp"

#include <hyprutils/path/Path.hpp>
#include <filesystem>
#include <cstdlib>

using namespace Config;

static UP<IConfigManager> g_mgr;

//
UP<IConfigManager> Config::createConfigManager() {
    // run this bitch
    const auto CFG_PATH = Supplementary::Jeremy::getMainConfigPath();

    if (!CFG_PATH) {
        LOG(Log::CRIT, "[cfg] Couldn't load config: {}", CFG_PATH.error());
        return nullptr;
    }

    if (CFG_PATH->type == Supplementary::Jeremy::CONFIG_TYPE_REGULAR)
        LOG(Log::DEBUG, "[cfg] Regular config at {}", CFG_PATH->path);
    else
        LOG(Log::DEBUG, "[cfg] Config is either explicit or special");

    return makeUnique<Lua::CConfigManager>();
}

// generates the default config if there is none, and binds the config values to the manager
static bool prepareConfig() {
    const auto            CFG_PATH = Supplementary::Jeremy::getMainConfigPath();
    std::filesystem::path filePath = CFG_PATH->path;

    std::error_code       ec;
    if (!std::filesystem::exists(filePath, ec) || ec) {
        if (ec) {
            LOG(Log::CRIT, "[cfg] Couldn't load config: {}", ec.message());
            return false;
        }

        // generate default. A special config is the safe mode recovery one.
        const bool SAFE_MODE = CFG_PATH->type == Supplementary::Jeremy::CONFIG_TYPE_SPECIAL;
        if (const auto v = mgr()->generateDefaultConfig(filePath, SAFE_MODE); !v) {
            LOG(Log::CRIT, "[cfg] Couldn't generate default config: {}", v.error());
            return false;
        }
    }

    for (const auto& v : Values::CONFIG_VALUES) {
        v->commence();
    }

    return true;
}

bool Config::initConfigManager() {
    if (mgr())
        return true;

    mgr() = createConfigManager();

    return mgr() && prepareConfig();
}

void IConfigManager::postInit() {
    if (!prepareConfig()) {
        LOG(Log::CRIT, "[cfg] Couldn't prepare the config, exiting");
        exit(1);
    }

    init();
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
