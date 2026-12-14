#include "FloatDefinition.hpp"

using namespace Config::Values;

CFloatDefinition::CFloatDefinition(const char* name, const char* description, Config::FLOAT def, SFloatDefinitionOptions&& options) :
    IValueDefinition(options.refresh, options.deprecationNotice), m_min(options.min), m_max(options.max), m_default(def) {
    m_name        = name;
    m_description = description;
}

const std::type_info* CFloatDefinition::underlying() const {
    return &typeid(decltype(m_default));
}

Config::FLOAT CFloatDefinition::defaultVal() const {
    return m_default;
}
