#include "LuaConfigUtils.hpp"
#include "LuaConfigInt.hpp"
#include "LuaConfigFloat.hpp"
#include "LuaConfigBool.hpp"
#include "LuaConfigString.hpp"
#include "LuaConfigColor.hpp"
#include "LuaConfigVec2.hpp"
#include "LuaConfigCssGap.hpp"
#include "LuaConfigCorners.hpp"
#include "LuaConfigFontWeight.hpp"
#include "LuaConfigGradient.hpp"
#include "LuaConfigExpressionVec2.hpp"
#include "../../values/types/IntDefinition.hpp"
#include "../../values/types/FloatDefinition.hpp"
#include "../../values/types/BoolDefinition.hpp"
#include "../../values/types/StringDefinition.hpp"
#include "../../values/types/ColorDefinition.hpp"
#include "../../values/types/Vec2Definition.hpp"
#include "../../values/types/CssGapDefinition.hpp"
#include "../../values/types/CornersDefinition.hpp"
#include "../../values/types/FontWeightDefinition.hpp"
#include "../../values/types/GradientDefinition.hpp"
#include "../../values/types/ExpressionVec2Definition.hpp"

using namespace Config;
using namespace Config::Lua;

SP<ILuaConfigValue> Lua::fromGenericValue(SP<Config::Values::IValueDefinition> v) {
    const auto populate = [&v](SP<ILuaConfigValue> val) -> SP<ILuaConfigValue> {
        val->setDefinition(v);
        return val;
    };

    if (auto p = dc<Config::Values::CIntDefinition*>(v.get()))
        return populate(makeShared<CLuaConfigInt>(p->defaultVal(), p->m_min, p->m_max, p->m_map));
    if (auto p = dc<Config::Values::CFloatDefinition*>(v.get()))
        return populate(makeShared<CLuaConfigFloat>(p->defaultVal(), p->m_min, p->m_max));
    if (auto p = dc<Config::Values::CBoolDefinition*>(v.get()))
        return populate(makeShared<CLuaConfigBool>(p->defaultVal()));
    if (auto p = dc<Config::Values::CStringDefinition*>(v.get()))
        return populate(makeShared<CLuaConfigString>(p->defaultVal(), p->validator()));
    if (auto p = dc<Config::Values::CColorDefinition*>(v.get()))
        return populate(makeShared<CLuaConfigColor>(p->defaultVal()));
    if (auto p = dc<Config::Values::CVec2Definition*>(v.get()))
        return populate(makeShared<CLuaConfigVec2>(p->defaultVal(), p->validator()));
    if (auto p = dc<Config::Values::CCornersDefinition*>(v.get()))
        return populate(makeShared<CLuaConfigCorners>(p->defaultVal().m_topLeft, p->m_min, p->m_max));
    if (auto p = dc<Config::Values::CCssGapDefinition*>(v.get()))
        return populate(makeShared<CLuaConfigCssGap>(p->defaultVal().m_top, p->m_min, p->m_max));
    if (auto p = dc<Config::Values::CFontWeightDefinition*>(v.get()))
        return populate(makeShared<CLuaConfigFontWeight>(p->defaultVal().m_value));
    if (auto p = dc<Config::Values::CGradientDefinition*>(v.get()))
        return populate(makeShared<CLuaConfigGradient>(p->defaultVal().m_colors.empty() ? CHyprColor{} : p->defaultVal().m_colors.front(), p->supportsWholeMonitor()));
    if (auto p = dc<Config::Values::CExpressionVec2Definition*>(v.get()))
        return populate(makeShared<CLuaConfigExpressionVec2>(p->defaultVal()));

    return nullptr;
}
