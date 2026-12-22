#include "SystemInfo.hpp"
#include "../../helpers/MiscFunctions.hpp"

#include "../../Compositor.hpp"
#include "../../core/Display.hpp"
#include "../../version.h"
#include "../../plugins/PluginAPI.hpp"
#include "../../config/ConfigManager.hpp"

#include <hyprutils/string/String.hpp>

#include <format>
#include <algorithm>

using namespace IPC::Socket1::SystemInfo;
using namespace Hyprutils::String;
using namespace IPC::Socket1;

static void trimTrailingComma(std::string& str) {
    if (!str.empty() && str.back() == ',')
        str.pop_back();
}

std::string SystemInfo::getStatus(eOutputFormat fmt) {
    Aquamarine::eBackendType backendType = Aquamarine::eBackendType::AQ_BACKEND_NULL;

    for (const auto& i : Core::display()->m_aqBackend->getImplementations()) {
        if (i->type() == Aquamarine::eBackendType::AQ_BACKEND_NULL || i->type() == Aquamarine::eBackendType::AQ_BACKEND_HEADLESS)
            continue;

        backendType = i->type();
        break;
    }

    std::string backendStr;

    switch (backendType) {
        case Aquamarine::AQ_BACKEND_DRM: backendStr = "drm"; break;
        case Aquamarine::AQ_BACKEND_WAYLAND: backendStr = "wayland"; break;
        default: backendStr = "error"; break;
    }

    if (fmt == IPC::Socket1::FORMAT_JSON) {

        return std::format(R"#(
{{
    "configProvider": "{}",
    "backend": "{}"
}}
)#",
                           Config::typeToString(Config::mgr()->type()), backendStr);
    }

    return std::format(R"#(
configProvider: {}
backend: {}
)#",
                       Config::typeToString(Config::mgr()->type()), backendStr);
}

std::string SystemInfo::getVersion(eOutputFormat fmt) {

    auto commitMsg = trim(GIT_COMMIT_MESSAGE);
    std::ranges::replace(commitMsg, '#', ' ');

    if (fmt == IPC::Socket1::FORMAT_NORMAL) {
        std::string result = std::format("Hyprland {} built from branch {} at commit {} {} ({}).\n"
                                         "Date: {}\n"
                                         "Tag: {}, commits: {}\n",
                                         HYPRLAND_VERSION, GIT_BRANCH, GIT_COMMIT_HASH, GIT_DIRTY, commitMsg, GIT_COMMIT_DATE, GIT_TAG, GIT_COMMITS);

        result += "\n";
        result += getBuiltSystemLibraryNames();
        result += "\n";
        result += "Version ABI string: ";
        result += __hyprland_api_get_hash();
        result += "\n";

#if (!ISDEBUG && !defined(NO_XWAYLAND) && !defined(BUILT_WITH_NIX))
        result += "no flags were set\n";
#else
        result += "flags set:\n";
#if ISDEBUG
        result += "debug\n";
#endif
#ifdef NO_XWAYLAND
        result += "no xwayland\n";
#endif
#ifdef BUILT_WITH_NIX
        result += "nix\n";
#endif
#endif
        return result;
    } else {
        std::string result = std::format(
            R"#({{
    "branch": "{}",
    "commit": "{}",
    "version": "{}",
    "dirty": {},
    "commit_message": "{}",
    "commit_date": "{}",
    "tag": "{}",
    "commits": "{}",
    "buildAquamarine": "{}",
    "buildHyprutils": "{}",
    "buildHyprcursor": "{}",
    "buildHyprgraphics": "{}",
    "systemAquamarine": "{}",
    "systemHyprutils": "{}",
    "systemHyprcursor": "{}",
    "systemHyprgraphics": "{}",
    "abiHash": "{}",
    "flags": [)#",
            GIT_BRANCH, GIT_COMMIT_HASH, HYPRLAND_VERSION, (GIT_DIRTY == std::string_view{"dirty"} ? "true" : "false"), escapeJSONStrings(commitMsg), GIT_COMMIT_DATE, GIT_TAG,
            GIT_COMMITS, AQUAMARINE_VERSION, HYPRUTILS_VERSION, HYPRCURSOR_VERSION, HYPRGRAPHICS_VERSION, getSystemLibraryVersion("aquamarine"),
            getSystemLibraryVersion("hyprutils"), getSystemLibraryVersion("hyprcursor"), getSystemLibraryVersion("hyprgraphics"), __hyprland_api_get_hash());

#if ISDEBUG
        result += "\"debug\",";
#endif
#ifdef NO_XWAYLAND
        result += "\"no xwayland\",";
#endif
#ifdef BUILT_WITH_NIX
        result += "\"nix\",";
#endif

        trimTrailingComma(result);

        result += "]\n}";

        return result;
    }

    return ""; // make the compiler happy
}
