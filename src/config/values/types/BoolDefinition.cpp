#include "BoolDefinition.hpp"

using namespace Config::Values;

CBoolDefinition::CBoolDefinition(const char* name, const char* description, bool def, SBoolDefinitionOptions&& options) :
    IValueDefinition(options.refresh, options.deprecationNotice), m_default(def) {
    m_name        = name;
    m_description = description;
}

const std::type_info* CBoolDefinition::underlying() const {
    return &typeid(decltype(m_default));
}

Config::BOOL CBoolDefinition::defaultVal() const {
    return m_default;
}
