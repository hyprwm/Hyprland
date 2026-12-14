#include "CssGapDefinition.hpp"

using namespace Config::Values;

CCssGapDefinition::CCssGapDefinition(const char* name, const char* description, double def, SCssGapDefinitionOptions&& options) :
    IValueDefinition(options.refresh, options.deprecationNotice), m_min(options.min), m_max(options.max), m_default(def) {
    m_name        = name;
    m_description = description;
}

const std::type_info* CCssGapDefinition::underlying() const {
    return &typeid(decltype(m_default));
}

const Config::CCssGapData& CCssGapDefinition::defaultVal() const {
    return m_default;
}
