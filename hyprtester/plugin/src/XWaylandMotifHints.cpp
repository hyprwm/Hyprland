#include "XWaylandMotifHints.hpp"
#include "globals.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <optional>
#include <string>
#include <src/includes.hpp>
#include <src/desktop/state/WindowState.hpp>
#include <src/desktop/view/window/Window.hpp>

// Write through the WM's connection without adding a production test API.
#ifndef NO_XWAYLAND
#define private public
#include <src/xwayland/XWM.hpp>
#undef private
#endif
#include <src/xwayland/XWayland.hpp>

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

namespace XWaylandMotifHints {
    struct SHints {
        uint32_t flags       = 0;
        uint32_t decorations = 0;
    };

    // Deletes the property without hints.
    static std::string setHints(const std::string& cls, const std::optional<SHints>& hints) {
#ifdef NO_XWAYLAND
        return "motif hints test requires XWayland support";
#else
        if (!XWayland::xwayland() || !XWayland::xwayland()->enabled() || !XWayland::xwayland()->m_wm)
            return "motif hints test requires a ready XWM";

        const auto WINDOWS = Desktop::windowState()->windows();
        const auto IT      = std::ranges::find_if(WINDOWS, [&](const auto& w) { return w->metadata().appID() == cls; });
        if (IT == WINDOWS.end())
            return std::format("no window with class '{}'", cls);

        const auto& BACKEND = (*IT)->backend();
        if (!BACKEND.isX11())
            return std::format("'{}' is not an X11 window", cls);

        const auto CONNECTION = XWayland::xwayland()->m_wm->getConnection();
        const auto XID        = sc<xcb_window_t>(BACKEND.clientID().id);
        const auto ATOM       = XWayland::HYPRATOMS["_MOTIF_WM_HINTS"];

        if (hints) {
            const std::array<uint32_t, 5> DATA = {hints->flags, 0, hints->decorations, 0, 0};
            xcb_change_property(CONNECTION, XCB_PROP_MODE_REPLACE, XID, ATOM, ATOM, 32, DATA.size(), DATA.data());
        } else
            xcb_delete_property(CONNECTION, XID, ATOM);

        xcb_flush(CONNECTION);
        return {};
#endif
    }

    static int luaSetMotifHints(lua_State* L) {
        const auto            CLS = luaL_checkstring(L, 1);
        std::optional<SHints> hints;
        if (!lua_isnoneornil(L, 2))
            hints = SHints{.flags = sc<uint32_t>(luaL_checkinteger(L, 2)), .decorations = sc<uint32_t>(luaL_checkinteger(L, 3))};

        bool failed = false;
        {
            const auto ERROR = setHints(CLS, hints);
            failed           = !ERROR.empty();
            if (failed)
                lua_pushstring(L, ERROR.c_str());
        }
        // All C++ state is gone before Lua can longjmp.
        return failed ? lua_error(L) : 0;
    }

    void registerFunctions() {
        if (!HyprlandAPI::addLuaFunction(PHANDLE, "test", "set_motif_hints", luaSetMotifHints))
            LOG(Log::ERR, "hyprtester plugin: failed to register hl.plugin.test.set_motif_hints");
    }
}
