#include "IntDefinition.hpp"

using namespace Config::Values;

CIntDefinition::CIntDefinition(const char* name, const char* description, Config::INTEGER def, SIntDefinitionOptions&& options) :
    IValueDefinition(options.refresh, options.deprecationNotice), m_min(options.min), m_max(options.max), m_map(std::move(options.map)), m_default(def) {
    m_name        = name;
    m_description = description;
}

const std::type_info* CIntDefinition::underlying() const {
    return &typeid(decltype(m_default));
}

Config::INTEGER CIntDefinition::defaultVal() const {
    return m_default;
}
