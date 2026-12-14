#include "PluginAPI.hpp"
#include "../helpers/MiscFunctions.hpp"
#include "../desktop/rule/Engine.hpp"
#include "../desktop/rule/effect/EffectValue.hpp"
#include "../desktop/view/window/WindowPresentation.hpp"
#include "../Compositor.hpp"
#include "../ipc/s1/S1.hpp"
#include "../plugins/PluginSystem.hpp"
#include "../managers/eventLoop/EventLoopManager.hpp"
#include "../config/ConfigManager.hpp"
#include "../config/lua/ConfigManager.hpp"
#include "../notification/NotificationOverlay.hpp"
#include "../layout/target/Target.hpp"
#include "../layout/supplementary/WorkspaceAlgoMatcher.hpp"
#include "event/EventBus.hpp"
#include <dlfcn.h>
#include <filesystem>

#if defined(__DragonFly__) || defined(__FreeBSD__) || defined(__NetBSD__)
#include <sys/sysctl.h>
#endif

#include <optional>
#include <sstream>

APICALL const char* __hyprland_api_get_hash() {
    static auto stripPatch = [](const char* ver) -> std::string {
        std::string_view v = ver;
        if (!v.contains('.'))
            return std::string{v};

        return std::string{v.substr(0, v.find_last_of('.'))};
    };

    static const std::string ver = std::format("{}_aq_{}_hu_{}_hg_{}_hc_{}", GIT_COMMIT_HASH, stripPatch(AQUAMARINE_VERSION), stripPatch(HYPRUTILS_VERSION),
                                               stripPatch(HYPRGRAPHICS_VERSION), stripPatch(HYPRCURSOR_VERSION));

    return ver.c_str();
}

APICALL SP<HOOK_CALLBACK_FN> HyprlandAPI::registerCallbackDynamic(HANDLE handle, const std::string& event, HOOK_CALLBACK_FN fn) {
    auto* const PLUGIN = g_pPluginSystem->getPluginByHandle(handle);

    if (!PLUGIN)
        return nullptr;

    //auto PFN = g_pHookSystem->hookDynamic(event, fn, handle);
    //PLUGIN->m_registeredCallbacks.emplace_back(event, WP<HOOK_CALLBACK_FN>(PFN));
    return nullptr;
}

APICALL bool HyprlandAPI::unregisterCallback(HANDLE handle, SP<HOOK_CALLBACK_FN> fn) {
    auto* const PLUGIN = g_pPluginSystem->getPluginByHandle(handle);

    if (!PLUGIN)
        return false;

    //g_pHookSystem->unhook(fn);
    // std::erase_if(PLUGIN->m_registeredCallbacks, [&](const auto& other) { return other.second.lock() == fn; });

    return true;
}

APICALL std::string HyprlandAPI::invokeHyprctlCommand(const std::string& call, const std::string& args, const std::string& format) {
    if (args.empty())
        return IPC::Socket1::sock()->invoke(std::format("{}/{}", format, call));
    else
        return IPC::Socket1::sock()->invoke(std::format("{}/{} {}", format, call, args));
}

APICALL bool HyprlandAPI::addLayout(HANDLE handle, const std::string& name, IHyprLayout* layout) {
    return false;
}

APICALL bool HyprlandAPI::removeLayout(HANDLE handle, IHyprLayout* layout) {
    return false;
}

APICALL bool HyprlandAPI::addTiledAlgo(HANDLE handle, const std::string& name, const std::type_info* typeInfo, std::function<UP<Layout::ITiledAlgorithm>()>&& factory) {
    auto* const PLUGIN = g_pPluginSystem->getPluginByHandle(handle);

    if (!PLUGIN)
        return false;

    PLUGIN->m_registeredAlgos.emplace_back(name);

    return Layout::Supplementary::algoMatcher()->registerTiledAlgo(name, typeInfo, std::move(factory));
}

APICALL bool HyprlandAPI::addFloatingAlgo(HANDLE handle, const std::string& name, const std::type_info* typeInfo, std::function<UP<Layout::IFloatingAlgorithm>()>&& factory) {
    auto* const PLUGIN = g_pPluginSystem->getPluginByHandle(handle);

    if (!PLUGIN)
        return false;

    PLUGIN->m_registeredAlgos.emplace_back(name);

    return Layout::Supplementary::algoMatcher()->registerFloatingAlgo(name, typeInfo, std::move(factory));
}

APICALL bool HyprlandAPI::removeAlgo(HANDLE handle, const std::string& name) {
    auto* const PLUGIN = g_pPluginSystem->getPluginByHandle(handle);

    if (!PLUGIN)
        return false;

    std::erase(PLUGIN->m_registeredAlgos, name);

    return Layout::Supplementary::algoMatcher()->unregisterAlgo(name);
}

APICALL bool HyprlandAPI::reloadConfig() {
    g_pEventLoopManager->doLater([] { Config::mgr()->reload(); });
    return true;
}

APICALL bool HyprlandAPI::addNotification(HANDLE handle, const std::string& text, const CHyprColor& color, const float timeMs) {
    auto* const PLUGIN = g_pPluginSystem->getPluginByHandle(handle);

    if (!PLUGIN)
        return false;

    Notification::overlay()->addNotification(text, color, timeMs);

    return true;
}

APICALL CFunctionHook* HyprlandAPI::createFunctionHook(HANDLE handle, const void* source, const void* destination) {
    auto* const PLUGIN = g_pPluginSystem->getPluginByHandle(handle);

    if (!PLUGIN)
        return nullptr;

    return g_pFunctionHookSystem->initHook(handle, const_cast<void*>(source), const_cast<void*>(destination));
}

APICALL bool HyprlandAPI::removeFunctionHook(HANDLE handle, CFunctionHook* hook) {
    auto* const PLUGIN = g_pPluginSystem->getPluginByHandle(handle);

    if (!PLUGIN)
        return false;

    return g_pFunctionHookSystem->removeHook(hook);
}

APICALL bool HyprlandAPI::addWindowDecoration(HANDLE handle, PHLWINDOW pWindow, SP<IHyprWindowDecoration>&& pDecoration) {
    auto* const PLUGIN = g_pPluginSystem->getPluginByHandle(handle);

    if (!PLUGIN)
        return false;

    if (!validMapped(pWindow) || !pDecoration)
        return false;

    PLUGIN->m_registeredDecorations.push_back(pDecoration.get());

    pWindow->presentation().addDecoration(std::move(pDecoration));

    return true;
}

APICALL bool HyprlandAPI::removeWindowDecoration(HANDLE handle, IHyprWindowDecoration* pDecoration) {
    auto* const PLUGIN = g_pPluginSystem->getPluginByHandle(handle);

    if (!PLUGIN)
        return false;

    for (auto const& w : Desktop::windowState()->windows()) {
        for (auto const& d : w->presentation().decorations()) {
            if (d.get() == pDecoration) {
                w->presentation().removeDecoration(pDecoration);
                return true;
            }
        }
    }

    return false;
}

APICALL void* HyprlandAPI::getFunctionAddressFromSignature(HANDLE handle, const std::string& sig) {
    auto* const PLUGIN = g_pPluginSystem->getPluginByHandle(handle);

    if (!PLUGIN)
        return nullptr;

    return dlsym(nullptr, sig.c_str());
}

APICALL bool HyprlandAPI::addDispatcher(HANDLE handle, const std::string& name, std::function<void(std::string)> handler) {
    return false;
}

APICALL bool HyprlandAPI::addDispatcherV2(HANDLE handle, const std::string& name, std::function<SDispatchResult(std::string)> handler) {
    return false;
}

APICALL bool HyprlandAPI::removeDispatcher(HANDLE handle, const std::string& name) {
    return false;
}

APICALL bool addNotificationV2(HANDLE handle, const std::unordered_map<std::string, std::any>& data) {
    auto* const PLUGIN = g_pPluginSystem->getPluginByHandle(handle);

    if (!PLUGIN)
        return false;

    try {
        auto iterator = data.find("text");
        if (iterator == data.end())
            return false;

        // mandatory
        std::string text;
        try {
            text = std::any_cast<std::string>(iterator->second);
        } catch (std::exception& e) {
            // attempt const char*
            text = std::any_cast<const char*>(iterator->second);
        }

        iterator = data.find("time");
        if (iterator == data.end())
            return false;

        const auto TIME = std::any_cast<uint64_t>(iterator->second);

        iterator = data.find("color");
        if (iterator == data.end())
            return false;

        const auto COLOR = std::any_cast<CHyprColor>(iterator->second);

        // optional
        eIcons icon = ICON_NONE;
        iterator    = data.find("icon");
        if (iterator != data.end())
            icon = std::any_cast<eIcons>(iterator->second);

        Notification::overlay()->addNotification(text, COLOR, TIME, icon);

    } catch (std::exception& e) {
        // bad any_cast most likely, plugin error
        return false;
    }

    return true;
}

APICALL std::vector<SFunctionMatch> HyprlandAPI::findFunctionsByName(HANDLE handle, const std::string& name) {
    auto* const PLUGIN = g_pPluginSystem->getPluginByHandle(handle);

    if (!PLUGIN)
        return std::vector<SFunctionMatch>{};

#if defined(KERN_PROC_PATHNAME)
    int mib[] = {
        CTL_KERN,
#if defined(__NetBSD__)
        KERN_PROC_ARGS,
        -1,
        KERN_PROC_PATHNAME,
#else
        KERN_PROC,
        KERN_PROC_PATHNAME,
        -1,
#endif
    };
    u_int  miblen        = sizeof(mib) / sizeof(mib[0]);
    char   exe[PATH_MAX] = "/nonexistent";
    size_t sz            = sizeof(exe);
    sysctl(mib, miblen, &exe, &sz, NULL, 0);
    const auto FPATH = std::filesystem::canonical(exe);
#elif defined(__OpenBSD__)
    // Neither KERN_PROC_PATHNAME nor /proc are supported
    const auto FPATH = std::filesystem::canonical("/usr/local/bin/Hyprland");
#else
    const auto FPATH = std::filesystem::canonical("/proc/self/exe");
#endif

#ifdef __clang__
    static const auto SYMBOLS          = execAndGet(std::format("llvm-nm -D -j \"{}\"", FPATH.string()).c_str());
    static const auto SYMBOLSDEMANGLED = execAndGet(std::format("llvm-nm -D -j --demangle \"{}\"", FPATH.string()).c_str());
    constexpr auto    NM_BINARY        = "llvm-nm";
#else
    static const auto SYMBOLS          = execAndGet(std::format("nm -D -j \"{}\"", FPATH.string()).c_str());
    static const auto SYMBOLSDEMANGLED = execAndGet(std::format("nm -D -j --demangle=auto \"{}\"", FPATH.string()).c_str());
    constexpr auto    NM_BINARY        = "nm";
#endif

    auto demangledFromID = [&](size_t id) -> std::string {
        size_t pos   = 0;
        size_t count = 0;
        while (count < id) {
            pos++;
            pos = SYMBOLSDEMANGLED.find('\n', pos);
            if (pos == std::string::npos)
                return "";
            count++;
        }

        // Skip the newline char itself
        if (pos != 0)
            pos++;

        return SYMBOLSDEMANGLED.substr(pos, SYMBOLSDEMANGLED.find('\n', pos) - pos);
    };

    if (SYMBOLS.empty()) {
        LOG(Log::ERR, R"(Unable to search for function "{}": no symbols found in binary (is "{}" in path?))", name, NM_BINARY);
        return {};
    }

    std::vector<SFunctionMatch> matches;

    std::istringstream          inStream(SYMBOLS);
    std::string                 line;
    int                         lineNo = 0;
    while (std::getline(inStream, line)) {
        if (line.contains(name)) {
            void* address = dlsym(nullptr, line.c_str());

            if (!address)
                continue;

            matches.push_back({address, line, demangledFromID(lineNo)});
        }
        lineNo++;
    }

    return matches;
}

APICALL SVersionInfo HyprlandAPI::getHyprlandVersion(HANDLE handle) {
    auto* const PLUGIN = g_pPluginSystem->getPluginByHandle(handle);

    if (!PLUGIN)
        return {};

    return {GIT_COMMIT_HASH, GIT_TAG, GIT_DIRTY != std::string(""), GIT_BRANCH, GIT_COMMIT_MESSAGE, GIT_COMMITS};
}

APICALL SP<IPC::Socket1::SCommand> HyprlandAPI::registerHyprCtlCommand(HANDLE handle, IPC::Socket1::SCommand cmd) {
    auto* const PLUGIN = g_pPluginSystem->getPluginByHandle(handle);

    if (!PLUGIN)
        return nullptr;

    auto PTR = IPC::Socket1::sock()->registerCommand(std::move(cmd));
    PLUGIN->m_registeredHyprctlCommands.push_back(PTR);
    return PTR;
}

APICALL bool HyprlandAPI::unregisterHyprCtlCommand(HANDLE handle, SP<IPC::Socket1::SCommand> cmd) {

    auto* const PLUGIN = g_pPluginSystem->getPluginByHandle(handle);

    if (!PLUGIN)
        return false;

    std::erase_if(PLUGIN->m_registeredHyprctlCommands, [&](const auto& other) { return !other || other == cmd; });
    IPC::Socket1::sock()->unregisterCommand(cmd);

    return true;
}

APICALL bool HyprlandAPI::Details::registerConfigValue(HANDLE handle, SP<Config::Values::IValueDefinition> definition) {
    if (!g_pPluginSystem->getPluginByHandle(handle) || !definition)
        return false;

    auto ret = Config::mgr()->registerPluginValue(handle, definition);
    if (!ret) {
        LOG(Log::ERR, "failed to register plugin value \"{}\": {}", definition->name(), ret.error());
        return false;
    }

    return true;
}

APICALL bool HyprlandAPI::addLuaFunction(HANDLE handle, const std::string& namespace_, const std::string& name, PLUGIN_LUA_FN fn) {
    auto* const PLUGIN = g_pPluginSystem->getPluginByHandle(handle);

    if (!PLUGIN)
        return false;

    if (!Config::mgr() || Config::mgr()->type() != Config::CONFIG_LUA)
        return false;

    auto ret = dynamicPointerCast<Config::Lua::CConfigManager>(WP<Config::IConfigManager>(Config::mgr()))->registerPluginLuaFunction(handle, namespace_, name, fn);
    if (!ret) {
        LOG(Log::ERR, "failed to register lua plugin function {}.{}: {}", namespace_, name, ret.error());
        return false;
    }

    return true;
}

APICALL bool HyprlandAPI::removeLuaFunction(HANDLE handle, const std::string& namespace_, const std::string& name) {
    auto* const PLUGIN = g_pPluginSystem->getPluginByHandle(handle);

    if (!PLUGIN)
        return false;

    if (!Config::mgr() || Config::mgr()->type() != Config::CONFIG_LUA)
        return false;

    auto ret = dynamicPointerCast<Config::Lua::CConfigManager>(WP<Config::IConfigManager>(Config::mgr()))->unregisterPluginLuaFunction(handle, namespace_, name);
    if (!ret) {
        LOG(Log::ERR, "failed to unregister lua plugin function {}.{}: {}", namespace_, name, ret.error());
        return false;
    }

    return true;
}

APICALL std::optional<uint16_t> HyprlandAPI::Details::addWindowEffect(HANDLE handle, SP<Config::Values::IValueDefinition> definition) {
    auto* const PLUGIN = g_pPluginSystem->getPluginByHandle(handle);

    if (!PLUGIN || !definition || !definition->name())
        return std::nullopt;

    const auto NAME = Config::Lua::CConfigManager::luaConfigValueName(definition->name());

    if (const auto EFFECT = Desktop::Rule::windowEffects()->get(NAME); EFFECT.has_value()) {
        if (std::ranges::find(PLUGIN->m_registeredWindowEffects, *EFFECT) == PLUGIN->m_registeredWindowEffects.end()) {
            LOG(Log::ERR, "failed to add plugin window effect \"{}\": name taken", NAME);
            return std::nullopt;
        }

        Desktop::Rule::windowEffects()->registerEffect(std::string{NAME}, std::move(definition));
        return *EFFECT;
    }

    const auto IDX = Desktop::Rule::windowEffects()->registerEffect(std::string{NAME}, std::move(definition));
    if (!IDX)
        return std::nullopt;

    PLUGIN->m_registeredWindowEffects.emplace_back(IDX);

    return IDX;
}

APICALL std::optional<uint16_t> HyprlandAPI::Details::addLayerEffect(HANDLE handle, SP<Config::Values::IValueDefinition> definition) {
    auto* const PLUGIN = g_pPluginSystem->getPluginByHandle(handle);

    if (!PLUGIN || !definition || !definition->name())
        return std::nullopt;

    const auto NAME = Config::Lua::CConfigManager::luaConfigValueName(definition->name());

    if (const auto EFFECT = Desktop::Rule::layerEffects()->get(NAME); EFFECT.has_value()) {
        if (std::ranges::find(PLUGIN->m_registeredLayerEffects, *EFFECT) == PLUGIN->m_registeredLayerEffects.end()) {
            LOG(Log::ERR, "failed to add plugin layer effect \"{}\": name taken", NAME);
            return std::nullopt;
        }

        Desktop::Rule::layerEffects()->registerEffect(std::string{NAME}, std::move(definition));
        return *EFFECT;
    }

    const auto IDX = Desktop::Rule::layerEffects()->registerEffect(std::string{NAME}, std::move(definition));
    if (!IDX)
        return std::nullopt;

    PLUGIN->m_registeredLayerEffects.emplace_back(IDX);

    return IDX;
}

APICALL bool HyprlandAPI::removeWindowEffect(HANDLE handle, SP<Desktop::Rule::IWindowEffectValue> effect) {
    auto* const PLUGIN = g_pPluginSystem->getPluginByHandle(handle);

    if (!PLUGIN || !effect)
        return false;

    const auto idx = effect->idx();

    if (std::ranges::find(PLUGIN->m_registeredWindowEffects, idx) == PLUGIN->m_registeredWindowEffects.end())
        return false;

    Desktop::Rule::ruleEngine()->removePluginWindowEffect(idx);
    Desktop::Rule::windowEffects()->unregisterEffect(idx);
    std::erase(PLUGIN->m_registeredWindowEffects, idx);
    return true;
}

APICALL bool HyprlandAPI::removeLayerEffect(HANDLE handle, SP<Desktop::Rule::ILayerEffectValue> effect) {
    auto* const PLUGIN = g_pPluginSystem->getPluginByHandle(handle);

    if (!PLUGIN || !effect)
        return false;

    const auto idx = effect->idx();

    if (std::ranges::find(PLUGIN->m_registeredLayerEffects, idx) == PLUGIN->m_registeredLayerEffects.end())
        return false;

    Desktop::Rule::ruleEngine()->removePluginLayerEffect(idx);
    Desktop::Rule::layerEffects()->unregisterEffect(idx);
    std::erase(PLUGIN->m_registeredLayerEffects, idx);
    return true;
}

APICALL bool HyprlandAPI::addEvent(HANDLE handle, SP<Event::CEventBus::CCustomEvent> event) {
    auto* const PLUGIN = g_pPluginSystem->getPluginByHandle(handle);

    if (!PLUGIN)
        return false;

    const auto ret = Event::bus()->addPluginEvent(event);
    if (!ret) {
        LOG(Log::ERR, ret.error());
        return false;
    }

    return true;
}

APICALL bool HyprlandAPI::removeEvent(HANDLE handle, const std::string& name) {
    auto* const PLUGIN = g_pPluginSystem->getPluginByHandle(handle);

    if (!PLUGIN)
        return false;

    const auto ret = Event::bus()->removePluginEvent(name);
    if (!ret) {
        LOG(Log::ERR, ret.error());
        return false;
    }

    return true;
}
