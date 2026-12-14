#pragma once

#include "LuaConfigValue.hpp"
#include "../../../helpers/memory/Memory.hpp"
#include "../../values/types/IValueDefinition.hpp"

namespace Config::Lua {
    SP<ILuaConfigValue> fromGenericValue(SP<Config::Values::IValueDefinition> v);
};
