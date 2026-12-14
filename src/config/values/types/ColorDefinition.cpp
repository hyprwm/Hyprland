#include "ColorDefinition.hpp"

using namespace Config::Values;

CColorDefinition::CColorDefinition(const char* name, const char* description, Config::INTEGER def, SColorDefinitionOptions&& options) :
    IValueDefinition(options.refresh, options.deprecationNotice), m_default(def) {
    m_name        = name;
    m_description = description;
}

const std::type_info* CColorDefinition::underlying() const {
    return &typeid(decltype(m_default));
}

Config::INTEGER CColorDefinition::defaultVal() const {
    return m_default;
}
