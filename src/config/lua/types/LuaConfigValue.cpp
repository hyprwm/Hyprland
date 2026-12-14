#include "LuaConfigValue.hpp"

#include "../../../macros.hpp"

using namespace Config;
using namespace Config::Lua;

void ILuaConfigValue::resetSetByUser() {
    m_bSetByUser = false;
}

bool ILuaConfigValue::setByUser() {
    return m_bSetByUser;
}

Supplementary::PropRefreshBits ILuaConfigValue::refreshBits() const {
    return m_definition ? m_definition->refreshBits() : 0;
}

void ILuaConfigValue::setDefinition(SP<Config::Values::IValueDefinition> definition) {
    m_definition = std::move(definition);
}

Config::INTEGER ILuaConfigValue::asInt() {
    RASSERT(false, "Lua config value cannot be read as int");
    return 0;
}

Config::FLOAT ILuaConfigValue::asFloat() {
    RASSERT(false, "Lua config value cannot be read as float");
    return 0.F;
}

Config::VEC2 ILuaConfigValue::asVec2() {
    RASSERT(false, "Lua config value cannot be read as vec2");
    return {};
}

Config::STRING ILuaConfigValue::asString() {
    RASSERT(false, "Lua config value cannot be read as string");
    return {};
}

std::optional<const char*> ILuaConfigValue::deprecationNotice() const {
    return m_definition ? m_definition->deprecationNotice() : std::nullopt;
}

const bool* ILuaConfigValue::setByUserPtr() const {
    return &m_bSetByUser;
}
