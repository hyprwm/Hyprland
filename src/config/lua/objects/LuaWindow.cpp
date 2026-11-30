#include "LuaWindow.hpp"
#include "LuaWorkspace.hpp"
#include "LuaMonitor.hpp"
#include "LuaGroup.hpp"
#include "LuaObjectHelpers.hpp"

#include "../../../desktop/view/window/Window.hpp"
#include "../../../desktop/view/window/WindowFullscreenPolicy.hpp"
#include "../../../desktop/view/window/WindowGroupMembership.hpp"
#include "../../../desktop/view/window/WindowSwallowController.hpp"
#include "../../../desktop/view/Group.hpp"
#include "../../../workspace/HLWorkspace.hpp"
#include "../../../desktop/state/FocusState.hpp"
#include "../../../desktop/history/WindowHistoryTracker.hpp"
#include "../../../layout/algorithm/Algorithm.hpp"
#include "../../../layout/algorithm/tiled/master/MasterAlgorithm.hpp"
#include "../../../layout/algorithm/tiled/scrolling/ScrollingAlgorithm.hpp"
#include "../../../layout/algorithm/tiled/dwindle/DwindleAlgorithm.hpp"
#include "../../../layout/space/Space.hpp"
#include "../../../layout/supplementary/WorkspaceAlgoMatcher.hpp"
#include "../../../managers/input/InputManager.hpp"
#include "../../../managers/fullscreen/FullscreenController.hpp"
#include "../../../layout/algorithm/FloatingAlgorithm.hpp"

#include <format>
#include <lua.h>
#include <string_view>

using namespace Config::Lua;

static constexpr const char* MT = "HL.Window";

//
static int getFocusHistoryID(const PHLWINDOWREF& wnd) {
    const auto& history = Desktop::History::windowTracker()->fullHistory();
    for (size_t i = 0; i < history.size(); ++i) {
        if (history[i] == wnd)
            return sc<int>(history.size() - i - 1); // reverse order for backwards compat
    }

    return -1;
}

static int windowEq(lua_State* L) {
    const auto* lhs = sc<PHLWINDOWREF*>(luaL_checkudata(L, 1, MT));
    const auto* rhs = sc<PHLWINDOWREF*>(luaL_checkudata(L, 2, MT));

    lua_pushboolean(L, *lhs == *rhs);
    return 1;
}

static int windowToString(lua_State* L) {
    const auto* ref = sc<PHLWINDOWREF*>(luaL_checkudata(L, 1, MT));
    const auto  w   = *ref;

    if (!w)
        lua_pushstring(L, "HL.Window(expired)");
    else
        lua_pushfstring(L, "HL.Window(%p)", w.get());

    return 1;
}

static int windowGetFloatingRestoreBox(lua_State* L) {
    const auto* ref = sc<PHLWINDOWREF*>(luaL_checkudata(L, 1, MT));
    const auto  w   = *ref;

    if (!w || !w->mapped()) {
        lua_pushnil(L);
        return 1;
    }
    const auto target = w->layoutTarget();
    if (!target || !target->floating()) {
        lua_pushnil(L);
        return 1;
    }
    const auto space = target->space();
    const auto algo  = space ? space->algorithm() : nullptr;
    if (!algo) {
        lua_pushnil(L);
        return 1;
    }
    const auto& floatAlgo = algo->floatingAlgo();
    if (!floatAlgo) {
        lua_pushnil(L);
        return 1;
    }
    const auto floatGeom = floatAlgo->getFloatingRestoreBox(target);
    if (!floatGeom.has_value()) {
        lua_pushnil(L);
        return 1;
    }
    lua_newtable(L);
    lua_pushinteger(L, sc<int>(floatGeom.value().x));
    lua_setfield(L, -2, "x");
    lua_pushinteger(L, sc<int>(floatGeom.value().y));
    lua_setfield(L, -2, "y");
    lua_pushinteger(L, sc<int>(floatGeom.value().width));
    lua_setfield(L, -2, "w");
    lua_pushinteger(L, sc<int>(floatGeom.value().height));
    lua_setfield(L, -2, "h");
    return 1;
}

static int windowIndex(lua_State* L) {
    const auto* ref = sc<PHLWINDOWREF*>(luaL_checkudata(L, 1, MT));
    const auto  w   = *ref;
    if (!w) {
        LOG(Log::DEBUG, "[lua] Tried to access an expired object");
        lua_pushnil(L);
        return 1;
    }

    const std::string_view key = luaL_checkstring(L, 2);

    if (key == "address")
        lua_pushstring(L, std::format("0x{:x}", reinterpret_cast<uintptr_t>(w.get())).c_str());
    else if (key == "mapped")
        lua_pushboolean(L, w->mapped());
    else if (key == "hidden")
        lua_pushboolean(L, w->isHidden());
    else if (key == "visible")
        lua_pushboolean(L, w->mapped() && w->acceptsInput() && w->alphaNonZero());
    else if (key == "accepts_input")
        lua_pushboolean(L, w->acceptsInput());
    else if (key == "at") {
        lua_newtable(L);
        lua_pushinteger(L, sc<int>(w->position(Desktop::View::IGeometric::GEOMETRIC_GOAL).x));
        lua_setfield(L, -2, "x");
        lua_pushinteger(L, sc<int>(w->position(Desktop::View::IGeometric::GEOMETRIC_GOAL).y));
        lua_setfield(L, -2, "y");
    } else if (key == "get_floating_restore_box") {
        lua_pushcfunction(L, windowGetFloatingRestoreBox);
    } else if (key == "size") {
        lua_newtable(L);
        lua_pushinteger(L, sc<int>(w->size(Desktop::View::IGeometric::GEOMETRIC_GOAL).x));
        lua_setfield(L, -2, "x");
        lua_pushinteger(L, sc<int>(w->size(Desktop::View::IGeometric::GEOMETRIC_GOAL).y));
        lua_setfield(L, -2, "y");
    } else if (key == "workspace") {
        if (w->m_workspace)
            Objects::CLuaWorkspace::push(L, w->m_workspace);
        else
            lua_pushnil(L);
    } else if (key == "floating")
        lua_pushboolean(L, w->isFloating());
    else if (key == "monitor") {
        const auto mon = w->m_monitor.lock();
        if (mon)
            Objects::CLuaMonitor::push(L, mon);
        else
            lua_pushnil(L);
    } else if (key == "class")
        lua_pushstring(L, w->metadata().appID().c_str());
    else if (key == "title")
        lua_pushstring(L, w->metadata().title().c_str());
    else if (key == "initial_class")
        lua_pushstring(L, w->metadata().initialAppID().c_str());
    else if (key == "initial_title")
        lua_pushstring(L, w->metadata().initialTitle().c_str());
    else if (key == "pid")
        lua_pushinteger(L, sc<lua_Integer>(w->backend().pid()));
    else if (key == "xwayland")
        lua_pushboolean(L, w->backend().isX11());
    else if (key == "csd")
        lua_pushboolean(L, w->backend().traits().csd);
    else if (key == "pinned")
        lua_pushboolean(L, sc<bool>(w->m_state & Desktop::View::WINDOW_STATE_PINNED));
    else if (key == "pin_fullscreened")
        lua_pushboolean(L, w->fullscreenPolicy().pinFullscreened());
    else if (key == "fullscreen") {
        if (!w.expired())
            lua_pushinteger(L, sc<lua_Integer>(sc<uint8_t>(Fullscreen::controller()->getFullscreenModes(w.lock()).internal)));
        else
            lua_pushnil(L);
    } else if (key == "fullscreen_client") {
        if (!w.expired())
            lua_pushinteger(L, sc<lua_Integer>(sc<uint8_t>(Fullscreen::controller()->getFullscreenModes(w.lock()).client)));
        else
            lua_pushnil(L);
    } else if (key == "allowed_over_fullscreen")
        lua_pushboolean(L, w->fullscreenPolicy().allowedOverFullscreen());
    else if (key == "fullscreen_handler") {
        if (!w.expired())
            lua_pushstring(L, Fullscreen::controller()->getFullscreenHandlerNameAsString(w.lock()).c_str());
        else
            lua_pushnil(L);
    } else if (key == "group") {
        if (!w->grouping().group()) {
            lua_pushnil(L);
            return 1;
        }

        Objects::CLuaGroup::push(L, w->grouping().group());
    } else if (key == "tags") {
        lua_newtable(L);

        int i = 1;
        for (const auto& tag : w->m_ruleApplicator->m_tagKeeper.getTags()) {
            lua_pushstring(L, tag.c_str());
            lua_rawseti(L, -2, i++);
        }
    } else if (key == "swallowing") {
        const auto swallowee = w->swallowing().swallowee();
        if (swallowee)
            Objects::CLuaWindow::push(L, swallowee);
        else
            lua_pushnil(L);
    } else if (key == "focus_history_id")
        lua_pushinteger(L, sc<lua_Integer>(getFocusHistoryID(w)));
    else if (key == "inhibiting_idle") {
        if (!w.expired())
            lua_pushboolean(L, g_pInputManager && g_pInputManager->isWindowInhibiting(w.lock(), false));
        else
            lua_pushnil(L);
    } else if (key == "xdg_tag") {
        const auto xdgTag = w->backend().metadata().tag;
        if (xdgTag)
            lua_pushstring(L, xdgTag->c_str());
        else
            lua_pushnil(L);
    } else if (key == "xdg_description") {
        const auto xdgDescription = w->backend().metadata().description;
        if (xdgDescription)
            lua_pushstring(L, xdgDescription->c_str());
        else
            lua_pushnil(L);
    } else if (key == "content_type")
        lua_pushstring(L, NContentType::toString(w->getContentType()).c_str());
    else if (key == "stable_id")
        lua_pushstring(L, std::format("{:x}", w->metadata().stableID()).c_str());
    else if (key == "layout") {
        if (w.expired()) {
            lua_pushnil(L);
            return 1;
        }

        const auto target = w->layoutTarget();
        if (!target || target->floating() || !w->m_workspace || !w->m_workspace->space()) {
            lua_pushnil(L);
            return 1;
        }

        const auto& algo = w->m_workspace->space()->algorithm();
        if (!algo || !algo->tiledAlgo()) {
            lua_pushnil(L);
            return 1;
        }

        const auto&       tiledAlgo = algo->tiledAlgo();
        const std::string name      = Layout::Supplementary::algoMatcher()->getNameForTiledAlgo(tiledAlgo.get());

        lua_newtable(L);
        lua_pushstring(L, name.c_str());
        lua_setfield(L, -2, "name");

        if (const auto* master = dynamic_cast<Layout::Tiled::CMasterAlgorithm*>(tiledAlgo.get())) {
            const auto node = master->getNodeFromTarget(target);
            if (node) {
                lua_pushboolean(L, node->isMaster);
                lua_setfield(L, -2, "is_master");

                lua_pushnumber(L, node->percMaster);
                lua_setfield(L, -2, "perc_master");

                lua_pushnumber(L, node->percSize);
                lua_setfield(L, -2, "perc_size");
            }
        } else if (auto* scrolling = dynamic_cast<Layout::Tiled::CScrollingAlgorithm*>(tiledAlgo.get())) {
            const auto data = scrolling->dataFor(target);
            if (data) {
                const auto col = data->column.lock();
                if (col) {
                    const auto scrollingData = col->scrollingData.lock();

                    lua_newtable(L);

                    if (scrollingData) {
                        lua_pushinteger(L, sc<lua_Integer>(scrollingData->idx(col)));
                        lua_setfield(L, -2, "index");
                    }

                    lua_pushnumber(L, col->getColumnWidth());
                    lua_setfield(L, -2, "width");

                    lua_newtable(L);
                    int i = 1;
                    for (const auto& td : col->targetDatas) {
                        const auto t = td->target.lock();
                        if (t) {
                            const auto win = t->window();
                            if (win) {
                                Objects::CLuaWindow::push(L, win);
                                lua_rawseti(L, -2, i++);
                            }
                        }
                    }
                    lua_setfield(L, -2, "windows");

                    lua_setfield(L, -2, "column");

                    lua_pushinteger(L, sc<lua_Integer>(col->idx(target)));
                    lua_setfield(L, -2, "index_in_column");
                }
            }
        }
    } else if (key == "active") {
        lua_pushboolean(L, w == Desktop::focusState()->window());
    } else if (key == "tearing_hint") {
        lua_pushboolean(L, sc<bool>(w->m_hints & Desktop::View::WINDOW_HINT_TEAR));
    } else
        lua_pushnil(L);

    return 1;
}

void Objects::CLuaWindow::setup(lua_State* L) {
    registerMetatable(L, MT, windowIndex, gcRef<PHLWINDOWREF>, windowEq, windowToString);
}

void Objects::CLuaWindow::push(lua_State* L, PHLWINDOWREF w) {
    if (!w) {
        lua_pushnil(L);
        return;
    }

    new (lua_newuserdata(L, sizeof(PHLWINDOWREF))) PHLWINDOWREF(w);
    luaL_getmetatable(L, MT);
    lua_setmetatable(L, -2);
}
