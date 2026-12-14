#pragma once

/*

Hyprland Plugin API.

Most documentation will be made with comments in this code, but more info can be also found on the wiki.

!WARNING!
The Hyprland API passes C++ objects over, so no ABI compatibility is guaranteed.
Make sure to compile your plugins with the same compiler as Hyprland, and ideally,
on the same machine.

See examples/examplePlugin for an example plugin

 * NOTE:
Feel like the API is missing something you'd like to use in your plugin? Open an issue on github!

*/

#define HYPRLAND_API_VERSION "0.2"

#include "../helpers/Color.hpp"
#include "HookSystem.hpp"
#include "../SharedDefs.hpp"
#include "../defines.hpp"
#include "../ipc/s1/S1.hpp"
#include "../version.h"
#include "../config/values/types/IValueDefinition.hpp"
#include "../config/values/types/ValueRef.hpp"
#include "../desktop/rule/effect/EffectValue.hpp"
#include "../event/EventBus.hpp"

#include <any>
#include <cstdint>
#include <format>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

using PLUGIN_DESCRIPTION_INFO = struct {
    std::string name;
    std::string description;
    std::string author;
    std::string version;
};

struct SFunctionMatch {
    void*       address = nullptr;
    std::string signature;
    std::string demangled;
};

struct SVersionInfo {
    std::string hash;
    std::string tag;
    bool        dirty = false;
    std::string branch;
    std::string message;
    std::string commits;
};

#define APICALL extern "C"
#define EXPORT  __attribute__((visibility("default")))
#define REQUIRED
#define OPTIONAL
#define HANDLE void*

// Internal declarations the inline API templates below need. Not meant for plugins.
namespace HyprlandAPI::Details {
    APICALL bool registerConfigValue(HANDLE handle, SP<Config::Values::IValueDefinition> definition);

    APICALL std::optional<uint16_t> addWindowEffect(HANDLE handle, SP<Config::Values::IValueDefinition> definition);
    APICALL std::optional<uint16_t> addLayerEffect(HANDLE handle, SP<Config::Values::IValueDefinition> definition);
}

// C ABI is needed to prevent symbol mangling, but we don't actually need C compatibility,
// so we ignore this warning about return types that are potentially incompatible with C.
#ifdef __clang__
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wreturn-type-c-linkage"
#endif

class IHyprLayout;
class IHyprWindowDecoration;
struct SConfigValue;
class Hypr_dummyClass {};
extern "C" {
struct lua_State;
}

namespace Layout {
    class ITiledAlgorithm;
    class IFloatingAlgorithm;
};

using HOOK_CALLBACK_FN = Hypr_dummyClass;
using PLUGIN_LUA_FN    = int (*)(lua_State* L);

/*
    These methods are for the plugin to implement
    Methods marked with REQUIRED are required.
*/

/*
    called pre-plugin init.
    In case of a version mismatch, will eject the .so.

    This function should not be modified, see the example plugin.
*/
using PPLUGIN_API_VERSION_FUNC = REQUIRED std::string (*)();
#define PLUGIN_API_VERSION          pluginAPIVersion
#define PLUGIN_API_VERSION_FUNC_STR "pluginAPIVersion"

/*
    called on plugin init. Passes a handle as the parameter, which the plugin should keep for identification later.
    The plugin should return a PLUGIN_DESCRIPTION_INFO struct with information about itself.

    Keep in mind this is executed synchronously, and as such any blocking calls to hyprland might hang. (e.g. system("hyprctl ..."))
*/
using PPLUGIN_INIT_FUNC = REQUIRED PLUGIN_DESCRIPTION_INFO (*)(HANDLE);
#define PLUGIN_INIT          pluginInit
#define PLUGIN_INIT_FUNC_STR "pluginInit"

/*
    called on plugin unload, if that was a user action. If the plugin is being unloaded by an error,
    this will not be called.

    Hooks are unloaded after exit.
*/
using PPLUGIN_EXIT_FUNC = OPTIONAL void (*)();
#define PLUGIN_EXIT          pluginExit
#define PLUGIN_EXIT_FUNC_STR "pluginExit"

/*
    End plugin methods
*/

// NOLINTNEXTLINE(readability-identifier-naming)
namespace HyprlandAPI {

    /*
        Deprecated: doesn't do anything anymore, use Event::bus()

        Register a dynamic (function) callback to a selected event.
        Pointer will be free'd by Hyprland on unregisterCallback().

        returns: a pointer to the newly allocated function. nullptr on fail.

        WARNING: Losing this pointer will unregister the callback!
    */
    APICALL [[deprecated]] [[nodiscard]] SP<HOOK_CALLBACK_FN> registerCallbackDynamic(HANDLE handle, const std::string& event, HOOK_CALLBACK_FN fn);

    /*
        Unregisters a callback. If the callback was dynamic, frees the memory.

        returns: true on success, false on fail

        Deprecated: just reset the pointer you received with registerCallbackDynamic
    */
    APICALL [[deprecated]] bool unregisterCallback(HANDLE handle, SP<HOOK_CALLBACK_FN> fn);

    /*
        Calls a hyprctl command.

        returns: the output (as in hyprctl)
    */
    APICALL std::string invokeHyprctlCommand(const std::string& call, const std::string& args, const std::string& format = "");

    /*
        Adds a layout to Hyprland.

        returns: true on success. False otherwise.

        deprecated: addTiledAlgo, addFloatingAlgo
    */
    APICALL [[deprecated]] bool addLayout(HANDLE handle, const std::string& name, IHyprLayout* layout);

    /*
        Removes an added layout from Hyprland.

        returns: true on success. False otherwise.

        deprecated: V2 removeAlgo
    */
    APICALL [[deprecated]] bool removeLayout(HANDLE handle, IHyprLayout* layout);

    /*
        Algorithm fns. Used for registering and removing. Return success.
    */
    APICALL bool addTiledAlgo(HANDLE handle, const std::string& name, const std::type_info* typeInfo, std::function<UP<Layout::ITiledAlgorithm>()>&& factory);
    APICALL bool addFloatingAlgo(HANDLE handle, const std::string& name, const std::type_info* typeInfo, std::function<UP<Layout::IFloatingAlgorithm>()>&& factory);
    APICALL bool removeAlgo(HANDLE handle, const std::string& name);

    /*
        Queues a config reload. Does not take effect immediately.

        returns: true on success. False otherwise.
    */
    APICALL bool reloadConfig();

    /*
        Adds a notification.

        returns: true on success. False otherwise.
    */
    APICALL bool addNotification(HANDLE handle, const std::string& text, const CHyprColor& color, const float timeMs);

    /*
        Creates a trampoline function hook to an internal hl func.

        returns: CFunctionHook*

        !WARNING! Hooks are *not* guaranteed any API stability. Internal methods may be removed, added, or renamed. Consider preferring the API whenever possible.
    */
    APICALL CFunctionHook* createFunctionHook(HANDLE handle, const void* source, const void* destination);

    /*
        Removes a trampoline function hook. Will unhook if still hooked.

        returns: true on success. False otherwise.

        !WARNING! Hooks are *not* guaranteed any API stability. Internal methods may be removed, added, or renamed. Consider preferring the API whenever possible.
    */
    APICALL bool removeFunctionHook(HANDLE handle, CFunctionHook* hook);

    /*
        Gets a function address from a signature.
        This is useful for hooking private functions.

        returns: function address, or nullptr on fail.

        Deprecated because of findFunctionsByName.
    */
    APICALL [[deprecated]] void* getFunctionAddressFromSignature(HANDLE handle, const std::string& sig);

    /*
        Adds a window decoration to a window

        returns: true on success. False otherwise.
    */
    APICALL bool addWindowDecoration(HANDLE handle, PHLWINDOW pWindow, SP<IHyprWindowDecoration>&& pDecoration);

    /*
        Removes a window decoration

        returns: true on success. False otherwise.
    */
    APICALL bool removeWindowDecoration(HANDLE handle, IHyprWindowDecoration* pDecoration);

    /*
        Adds a keybind dispatcher.

        returns: true on success. False otherwise.

        DEPRECATED: use addDispatcherV2
    */
    APICALL [[deprecated]] bool addDispatcher(HANDLE handle, const std::string& name, std::function<void(std::string)> handler);

    /*
        Adds a keybind dispatcher.

        returns: true on success. False otherwise.
    */
    APICALL bool addDispatcherV2(HANDLE handle, const std::string& name, std::function<SDispatchResult(std::string)> handler);

    /*
        Removes a keybind dispatcher.

        returns: true on success. False otherwise.
    */
    APICALL bool removeDispatcher(HANDLE handle, const std::string& name);

    /*
        Adds a notification.

        data has to contain:
         - text: std::string or const char*
         - time: uint64_t
         - color: CHyprColor -> CHyprColor(0) will apply the default color for the notification icon

        data may contain:
         - icon: eIcons

        returns: true on success. False otherwise.
    */
    APICALL bool addNotificationV2(HANDLE handle, const std::unordered_map<std::string, std::any>& data);

    /*
        Returns a vector of found functions matching the provided name.

        These addresses will not change, and should be made static. Lookups are slow.

        Empty means either none found or handle was invalid
    */
    APICALL std::vector<SFunctionMatch> findFunctionsByName(HANDLE handle, const std::string& name);

    /*
        Returns the hyprland version data. It's highly advised to not run plugins compiled
        for a different hash.
    */
    APICALL SVersionInfo getHyprlandVersion(HANDLE handle);

    /*
        Registers a hyprctl command

        returns: Pointer. Nullptr on fail.
    */
    APICALL SP<IPC::Socket1::SCommand> registerHyprCtlCommand(HANDLE handle, IPC::Socket1::SCommand cmd);

    /*
        Unregisters a hyprctl command

        returns: true on success. False otherwise.
    */
    APICALL bool unregisterHyprCtlCommand(HANDLE handle, SP<IPC::Socket1::SCommand> cmd);

    /*
        Register a new config value definition and return a live handle to its value.

        The definition covers the name, description, default and bounds; the returned handle
        reads the current value from the config manager. It can also be used to register
        window / layer rule effects with the same definition, e.g.
        addWindowEffect(handle, value->definition()).

        Please note this value name must start with plugin:, e.g. plugin:my_plugin:value

        returns: The value handle. nullptr on failure.
    */
    template <typename TDefinition>
    SP<Config::Values::CValueRef<TDefinition>> addConfigValue(HANDLE handle, SP<TDefinition> definition) {
        if (!Details::registerConfigValue(handle, definition))
            return nullptr;

        return makeShared<Config::Values::CValueRef<TDefinition>>(definition);
    }

    /*
        Register a plugin-owned Lua C callback under hl.plugin.<namespace>.<name>.

        Callbacks are removed automatically on plugin unload.

        returns: true on success. False otherwise.
    */
    APICALL bool addLuaFunction(HANDLE handle, const std::string& namespace_, const std::string& name, PLUGIN_LUA_FN fn);

    /*
        Unregister a plugin-owned Lua C callback from hl.plugin.<namespace>.<name>.

        returns: true on success. False otherwise.
    */
    APICALL bool removeLuaFunction(HANDLE handle, const std::string& namespace_, const std::string& name);

    /*
        Register a plugin-owned dynamic window rule effect.

        The effect is named after the definition, with ':' converted to '.', the same
        way config values are accessed from Lua. A value named plugin:my_plugin:image
        is therefore set as hl.window_rule({ plugin = { my_plugin = { image = ... } } }).

        The returned handle reads per-window values of this effect, typed after the
        definition, e.g. SP<Desktop::Rule::Values::StringValue>. Values stay owned by
        the window's rule applicator.

        Removed automatically on plugin unload.

        returns: The effect handle. nullptr on failure.
    */
    template <typename TDefinition>
    SP<Desktop::Rule::CWindowEffectValue<TDefinition>> addWindowEffect(HANDLE handle, SP<TDefinition> definition) {
        const auto IDX = Details::addWindowEffect(handle, definition);
        return IDX ? makeShared<Desktop::Rule::CWindowEffectValue<TDefinition>>(*IDX) : nullptr;
    }

    /*
        Register a plugin-owned dynamic layer rule effect.

        See addWindowEffect. The handle is typed after the definition, e.g.
        SP<Desktop::Rule::LayerValues::StringValue>.

        Removed automatically on plugin unload.

        returns: The effect handle. nullptr on failure.
    */
    template <typename TDefinition>
    SP<Desktop::Rule::CLayerEffectValue<TDefinition>> addLayerEffect(HANDLE handle, SP<TDefinition> definition) {
        const auto IDX = Details::addLayerEffect(handle, definition);
        return IDX ? makeShared<Desktop::Rule::CLayerEffectValue<TDefinition>>(*IDX) : nullptr;
    }

    /*
        Unregister a window rule effect.

        Takes any handle returned by addWindowEffect().

        returns: true on success. False otherwise.
    */
    APICALL bool removeWindowEffect(HANDLE handle, SP<Desktop::Rule::IWindowEffectValue> effect);

    /*
        Unregister a layer rule effect.

        Takes any handle returned by addLayerEffect().

        returns: true on success. False otherwise.
    */
    APICALL bool removeLayerEffect(HANDLE handle, SP<Desktop::Rule::ILayerEffectValue> effect);

    /*
        Add a plugin-owned event that can be used with hl.on("<name>", ...)

        returns: true on success. False otherwise.
    */
    APICALL bool addEvent(HANDLE handle, SP<Event::CEventBus::CCustomEvent> event);

    /*
        Remove a plugin-owned event from hl.on("<name>", ...)

        returns: true on success. False otherwise.
    */
    APICALL bool removeEvent(HANDLE handle, const std::string& name);

};

// NOLINTBEGIN
/*
    Get the descriptive string this plugin/server was compiled with.

    This function will end up in both hyprland and any/all plugins,
    and can be found by a simple dlsym()

    _get_hash() is server,
    _get_client_hash() is client.
*/
APICALL EXPORT const char*        __hyprland_api_get_hash();
APICALL inline EXPORT const char* __hyprland_api_get_client_hash() {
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
// NOLINTEND

#ifdef __clang__
#pragma clang diagnostic pop
#endif
