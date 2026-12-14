#include "CornersDefinition.hpp"

using namespace Config::Values;

CCornersDefinition::CCornersDefinition(const char* name, const char* description, Config::INTEGER def, SCornersDefinitionOptions&& options) :
    IValueDefinition(options.refresh, options.deprecationNotice), m_min(options.min), m_max(options.max), m_default(def) {
    m_name        = name;
    m_description = description;
}

const std::type_info* CCornersDefinition::underlying() const {
    return &typeid(decltype(m_default));
}

const Config::CCornersData& CCornersDefinition::defaultVal() const {
    return m_default;
}
