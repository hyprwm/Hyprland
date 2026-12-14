#include <config/lua/types/LuaConfigUtils.hpp>

#include <config/lua/types/LuaConfigBool.hpp>
#include <config/lua/types/LuaConfigColor.hpp>
#include <config/lua/types/LuaConfigCorners.hpp>
#include <config/lua/types/LuaConfigCssGap.hpp>
#include <config/lua/types/LuaConfigFloat.hpp>
#include <config/lua/types/LuaConfigFontWeight.hpp>
#include <config/lua/types/LuaConfigGradient.hpp>
#include <config/lua/types/LuaConfigInt.hpp>
#include <config/lua/types/LuaConfigString.hpp>
#include <config/lua/types/LuaConfigVec2.hpp>

#include <config/values/types/BoolDefinition.hpp>
#include <config/values/types/ColorDefinition.hpp>
#include <config/values/types/CornersDefinition.hpp>
#include <config/values/types/CssGapDefinition.hpp>
#include <config/values/types/FloatDefinition.hpp>
#include <config/values/types/FontWeightDefinition.hpp>
#include <config/values/types/GradientDefinition.hpp>
#include <config/values/types/IntDefinition.hpp>
#include <config/values/types/StringDefinition.hpp>
#include <config/values/types/Vec2Definition.hpp>
#include <config/values/ConfigValues.hpp>

#include <gtest/gtest.h>

#include <algorithm>

extern "C" {
#include <lauxlib.h>
}

using namespace Config;
using namespace Config::Lua;

namespace {
    class CLuaState {
      public:
        CLuaState() : m_lua(luaL_newstate()) {
            ;
        }

        ~CLuaState() {
            if (m_lua)
                lua_close(m_lua);
        }

        lua_State* get() const {
            return m_lua;
        }

      private:
        lua_State* m_lua = nullptr;
    };

    class CUnsupportedValue : public Values::IValueDefinition {
      public:
        CUnsupportedValue() : Values::IValueDefinition(0) {
            m_name        = "unsupported";
            m_description = "unsupported";
        }

        const std::type_info* underlying() const override {
            return &typeid(void);
        }
    };
}

TEST(ConfigLuaUtils, fromGenericValueMapsSupportedTypes) {
    {
        auto out = fromGenericValue(makeShared<Values::CIntDefinition>("a", "", 1));
        ASSERT_NE(out.get(), nullptr);
        EXPECT_NE(dynamic_cast<CLuaConfigInt*>(out.get()), nullptr);
    }
    {
        auto out = fromGenericValue(makeShared<Values::CFloatDefinition>("a", "", 1.F));
        ASSERT_NE(out.get(), nullptr);
        EXPECT_NE(dynamic_cast<CLuaConfigFloat*>(out.get()), nullptr);
    }
    {
        auto out = fromGenericValue(makeShared<Values::CBoolDefinition>("a", "", true));
        ASSERT_NE(out.get(), nullptr);
        EXPECT_NE(dynamic_cast<CLuaConfigBool*>(out.get()), nullptr);
    }
    {
        auto out = fromGenericValue(makeShared<Values::CStringDefinition>("a", "", "x"));
        ASSERT_NE(out.get(), nullptr);
        EXPECT_NE(dynamic_cast<CLuaConfigString*>(out.get()), nullptr);
    }
    {
        auto out = fromGenericValue(makeShared<Values::CColorDefinition>("a", "", 0xFF000000));
        ASSERT_NE(out.get(), nullptr);
        EXPECT_NE(dynamic_cast<CLuaConfigColor*>(out.get()), nullptr);
    }
    {
        auto out = fromGenericValue(makeShared<Values::CVec2Definition>("a", "", VEC2{1, 2}));
        ASSERT_NE(out.get(), nullptr);
        EXPECT_NE(dynamic_cast<CLuaConfigVec2*>(out.get()), nullptr);
    }
    {
        auto out = fromGenericValue(makeShared<Values::CCssGapDefinition>("a", "", 5));
        ASSERT_NE(out.get(), nullptr);
        EXPECT_NE(dynamic_cast<CLuaConfigCssGap*>(out.get()), nullptr);
    }
    {
        auto out = fromGenericValue(makeShared<Values::CFontWeightDefinition>("a", "", 500));
        ASSERT_NE(out.get(), nullptr);
        EXPECT_NE(dynamic_cast<CLuaConfigFontWeight*>(out.get()), nullptr);
    }
    {
        auto out = fromGenericValue(makeShared<Values::CGradientDefinition>("a", "", CHyprColor(0xFF112233)));
        ASSERT_NE(out.get(), nullptr);
        EXPECT_NE(dynamic_cast<CLuaConfigGradient*>(out.get()), nullptr);
    }
}

TEST(ConfigLuaUtils, fromGenericValueReturnsNullForUnsupportedType) {
    auto out = fromGenericValue(makeShared<CUnsupportedValue>());
    EXPECT_EQ(out.get(), nullptr);
}

TEST(ConfigLuaUtils, cornersDispatchUsesTypeAndCopiesArbitraryBounds) {
    CLuaState  state;
    const auto lua     = state.get();
    const auto refresh = Supplementary::REFRESH_WINDOW_STATES | Supplementary::REFRESH_BLUR_FB;
    const auto source  = makeShared<Values::CCornersDefinition>("arbitrary:corners", "", -10, Values::SCornersDefinitionOptions{.min = -20, .max = 200, .refresh = refresh});
    const auto out     = fromGenericValue(source);
    ASSERT_NE(out.get(), nullptr);
    const auto value = dynamic_cast<CLuaConfigCorners*>(out.get());
    ASSERT_NE(value, nullptr);
    EXPECT_EQ(out->refreshBits(), refresh);
    EXPECT_EQ(*out->underlying(), typeid(CCornersData));

    for (const auto bound : {-20, 200}) {
        lua_pushinteger(lua, bound);
        ASSERT_EQ(value->parse(lua).errorCode, PARSE_ERROR_OK);
        EXPECT_TRUE(value->parsed().isUniform());
        EXPECT_EQ(value->parsed().m_topLeft, bound);
        EXPECT_EQ(lua_gettop(lua), 1);
        lua_pop(lua, 1);
    }

    ASSERT_EQ(luaL_dostring(lua, "return {top_left = -20, top_right = 200, bottom_right = -10, bottom_left = 150}"), LUA_OK);
    ASSERT_EQ(value->parse(lua).errorCode, PARSE_ERROR_OK);
    lua_pop(lua, 1);
    EXPECT_EQ(value->toString(), "-20 200 -10 150");

    for (const auto bound : {-21, 201}) {
        lua_pushinteger(lua, bound);
        EXPECT_EQ(value->parse(lua).errorCode, PARSE_ERROR_OUT_OF_RANGE);
        EXPECT_EQ(lua_gettop(lua), 1);
        EXPECT_EQ(value->toString(), "-20 200 -10 150");
        lua_pop(lua, 1);

        for (const auto field : {"top_left", "top_right", "bottom_right", "bottom_left"}) {
            SCOPED_TRACE(field);
            ASSERT_EQ(luaL_dostring(lua, std::format("return {{{} = {}}}", field, bound).c_str()), LUA_OK);
            EXPECT_EQ(value->parse(lua).errorCode, PARSE_ERROR_OUT_OF_RANGE);
            EXPECT_EQ(lua_gettop(lua), 1);
            EXPECT_EQ(value->toString(), "-20 200 -10 150");
            lua_pop(lua, 1);
        }
    }

    value->reset();
    value->push(lua);
    EXPECT_TRUE(lua_isinteger(lua, -1));
    EXPECT_EQ(lua_tointeger(lua, -1), -10);
}

TEST(ConfigLuaUtils, fromGenericValueCopiesRefreshBits) {
    const auto REFRESH = Config::Supplementary::REFRESH_LAYOUTS | Config::Supplementary::REFRESH_WINDOW_STATES;

    auto       out = fromGenericValue(makeShared<Values::CIntDefinition>("a", "", 1, Values::SIntDefinitionOptions{.refresh = REFRESH}));
    ASSERT_NE(out.get(), nullptr);
    EXPECT_EQ(out->refreshBits(), REFRESH);
}

TEST(ConfigLuaUtils, fromGenericValuePropagatesWholeMonitorCapability) {
    CLuaState  state;
    const auto lua = state.get();

    for (const bool supported : {false, true}) {
        SCOPED_TRACE(supported);
        auto out   = fromGenericValue(makeShared<Values::CGradientDefinition>("a", "", CHyprColor(0xFF112233), Values::SGradientDefinitionOptions{.supportsWholeMonitor = supported}));
        auto value = dynamic_cast<CLuaConfigGradient*>(out.get());
        ASSERT_NE(value, nullptr);
        const auto original = value->parsed();

        ASSERT_EQ(luaL_dostring(lua, "return { colors = { '0xFF445566' }, angle = 90, whole_monitor = true }"), LUA_OK);
        EXPECT_EQ(value->parse(lua).errorCode, supported ? PARSE_ERROR_OK : PARSE_ERROR_BAD_VALUE);
        EXPECT_EQ(value->setByUser(), supported);
        if (supported) {
            EXPECT_TRUE(value->parsed().m_wholeMonitor);
            EXPECT_EQ(value->toString(), "0xFF445566 whole_monitor 90deg");
        } else {
            EXPECT_EQ(value->parsed(), original);
            EXPECT_EQ(value->parsed().m_colorsOkLabA, original.m_colorsOkLabA);
        }

        lua_pushboolean(lua, false);
        lua_setfield(lua, -2, "whole_monitor");
        EXPECT_EQ(value->parse(lua).errorCode, PARSE_ERROR_OK);
        lua_pop(lua, 1);
        EXPECT_FALSE(value->parsed().m_wholeMonitor);
        EXPECT_EQ(value->toString(), "0xFF445566 90deg");
    }
}

TEST(ConfigLuaUtils, wholeMonitorIsSupportedOnlyByBorderGradients) {
    static constexpr std::string_view SUPPORTED[] = {
        "general:col.active_border", "general:col.inactive_border", "general:col.nogroup_border",     "general:col.nogroup_border_active",
        "group:col.border_active",   "group:col.border_inactive",   "group:col.border_locked_active", "group:col.border_locked_inactive",
    };

    CLuaState  state;
    const auto lua            = state.get();
    size_t     supportedCount = 0;

    for (const auto& generic : Values::getConfigValues()) {
        if (!dynamic_cast<Values::CGradientDefinition*>(generic.get()))
            continue;

        const std::string_view name = generic->name();
        SCOPED_TRACE(name);
        const bool supported = std::ranges::find(SUPPORTED, name) != std::end(SUPPORTED);
        auto       out       = fromGenericValue(generic);
        ASSERT_NE(out.get(), nullptr);
        ASSERT_EQ(luaL_dostring(lua, "return { colors = { '0xFF112233', '0xFF445566' }, whole_monitor = true }"), LUA_OK);
        EXPECT_EQ(out->parse(lua).errorCode, supported ? PARSE_ERROR_OK : PARSE_ERROR_BAD_VALUE);
        lua_pop(lua, 1);

        if (!supported)
            continue;

        ++supportedCount;
        EXPECT_NE(out->refreshBits() & Supplementary::REFRESH_WINDOW_STATES, 0);
        if (!name.starts_with("group:"))
            continue;

        EXPECT_NE(out->refreshBits() & Supplementary::REFRESH_GRADIENTS_GROUPBAR, 0);
    }

    EXPECT_EQ(supportedCount, std::size(SUPPORTED));
}

TEST(ConfigValues, valueOptionsCopyDeprecationNotice) {
    constexpr const char* NOTICE = "use another option";

    const auto            checkNotice = [NOTICE](const Values::IValueDefinition& value) {
        const auto notice = value.deprecationNotice();
        ASSERT_TRUE(notice.has_value());
        EXPECT_STREQ(*notice, NOTICE);
    };

    checkNotice(*makeShared<Values::CBoolDefinition>("a", "", false, Values::SBoolDefinitionOptions{.deprecationNotice = NOTICE}));
    checkNotice(*makeShared<Values::CColorDefinition>("a", "", 0, Values::SColorDefinitionOptions{.deprecationNotice = NOTICE}));
    checkNotice(*makeShared<Values::CCornersDefinition>("a", "", 0, Values::SCornersDefinitionOptions{.deprecationNotice = NOTICE}));
    checkNotice(*makeShared<Values::CCssGapDefinition>("a", "", 0, Values::SCssGapDefinitionOptions{.deprecationNotice = NOTICE}));
    checkNotice(*makeShared<Values::CFloatDefinition>("a", "", 0.F, Values::SFloatDefinitionOptions{.deprecationNotice = NOTICE}));
    checkNotice(*makeShared<Values::CFontWeightDefinition>("a", "", 400, Values::SFontWeightDefinitionOptions{.deprecationNotice = NOTICE}));
    checkNotice(*makeShared<Values::CGradientDefinition>("a", "", CHyprColor(0), Values::SGradientDefinitionOptions{.deprecationNotice = NOTICE}));
    checkNotice(*makeShared<Values::CIntDefinition>("a", "", 0, Values::SIntDefinitionOptions{.deprecationNotice = NOTICE}));
    checkNotice(*makeShared<Values::CStringDefinition>("a", "", "", Values::SStringDefinitionOptions{.deprecationNotice = NOTICE}));
    checkNotice(*makeShared<Values::CVec2Definition>("a", "", VEC2{}, Values::SVec2DefinitionOptions{.deprecationNotice = NOTICE}));

    const auto defaultValue = makeShared<Values::CBoolDefinition>("a", "", false);
    EXPECT_FALSE(defaultValue->deprecationNotice().has_value());
}

TEST(ConfigLuaUtils, fromGenericValueCopiesValidationMetadata) {
    CLuaState  state;
    const auto lua = state.get();

    {
        auto out = fromGenericValue(
            makeShared<Values::CIntDefinition>("a", "", 1, Values::SIntDefinitionOptions{.min = 0, .max = 2, .map = std::unordered_map<std::string, INTEGER>{{"mapped", 2}}}));
        auto value = dynamic_cast<CLuaConfigInt*>(out.get());
        ASSERT_NE(value, nullptr);

        lua_pushstring(lua, "mapped");
        EXPECT_EQ(value->parse(lua).errorCode, PARSE_ERROR_OK);
        lua_pop(lua, 1);

        lua_pushinteger(lua, 3);
        EXPECT_EQ(value->parse(lua).errorCode, PARSE_ERROR_OUT_OF_RANGE);
        lua_pop(lua, 1);
    }

    {
        auto out   = fromGenericValue(makeShared<Values::CFloatDefinition>("a", "", 0.F, Values::SFloatDefinitionOptions{.min = -1.F, .max = 1.F}));
        auto value = dynamic_cast<CLuaConfigFloat*>(out.get());
        ASSERT_NE(value, nullptr);

        lua_pushnumber(lua, -2.F);
        EXPECT_EQ(value->parse(lua).errorCode, PARSE_ERROR_OUT_OF_RANGE);
        lua_pop(lua, 1);
    }

    {
        auto out = fromGenericValue(
            makeShared<Values::CStringDefinition>("a", "", "valid", Values::SStringDefinitionOptions{.validator = [](const STRING& value) -> std::expected<void, std::string> {
                                                 if (value == "valid")
                                                     return {};
                                                 return std::unexpected("invalid value");
                                             }}));
        auto value = dynamic_cast<CLuaConfigString*>(out.get());
        ASSERT_NE(value, nullptr);

        lua_pushstring(lua, "invalid");
        EXPECT_EQ(value->parse(lua).errorCode, PARSE_ERROR_BAD_VALUE);
        lua_pop(lua, 1);
    }

    {
        auto out =
            fromGenericValue(makeShared<Values::CVec2Definition>("a", "", VEC2{}, Values::SVec2DefinitionOptions{.validator = [](const VEC2& value) -> std::expected<void, std::string> {
                                                                if (value.x >= 0 && value.y >= 0)
                                                                    return {};
                                                                return std::unexpected("negative component");
                                                            }}));
        auto value = dynamic_cast<CLuaConfigVec2*>(out.get());
        ASSERT_NE(value, nullptr);

        lua_createtable(lua, 2, 0);
        lua_pushnumber(lua, -1);
        lua_rawseti(lua, -2, 1);
        lua_pushnumber(lua, 0);
        lua_rawseti(lua, -2, 2);
        EXPECT_EQ(value->parse(lua).errorCode, PARSE_ERROR_BAD_VALUE);
        lua_pop(lua, 1);
    }

    {
        auto out   = fromGenericValue(makeShared<Values::CCssGapDefinition>("a", "", 1.25, Values::SCssGapDefinitionOptions{.min = -0.5, .max = 2.5}));
        auto value = dynamic_cast<CLuaConfigCssGap*>(out.get());
        ASSERT_NE(value, nullptr);

        EXPECT_DOUBLE_EQ(value->parsed().m_top, 1.25);
        for (const double gap : {-0.5, 2.5}) {
            lua_pushnumber(lua, gap);
            EXPECT_EQ(value->parse(lua).errorCode, PARSE_ERROR_OK);
            lua_pop(lua, 1);
            EXPECT_DOUBLE_EQ(value->parsed().m_top, gap);
        }
        for (const double gap : {-0.75, 2.75}) {
            lua_pushnumber(lua, gap);
            EXPECT_EQ(value->parse(lua).errorCode, PARSE_ERROR_OUT_OF_RANGE);
            lua_pop(lua, 1);
        }
    }
}

TEST(ConfigLuaUtils, typedAccessorsReadStoredValues) {
    CLuaConfigBool   boolFalse(false);
    CLuaConfigBool   boolTrue(true);
    CLuaConfigInt    intValue(2);
    CLuaConfigFloat  floatValue(1.25F);
    CLuaConfigVec2   vecValue({3, 4});
    CLuaConfigString stringValue("value");

    EXPECT_EQ(boolFalse.asInt(), 0);
    EXPECT_EQ(boolTrue.asInt(), 1);
    EXPECT_EQ(intValue.asInt(), 2);
    EXPECT_FLOAT_EQ(floatValue.asFloat(), 1.25F);

    const auto vec = vecValue.asVec2();
    EXPECT_EQ(vec.x, 3);
    EXPECT_EQ(vec.y, 4);
    EXPECT_EQ(stringValue.asString(), "value");
}
