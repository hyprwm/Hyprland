#include "FontWeightDefinition.hpp"

using namespace Config::Values;

CFontWeightDefinition::CFontWeightDefinition(const char* name, const char* description, Config::INTEGER def, SFontWeightDefinitionOptions&& options) :
    IValueDefinition(options.refresh, options.deprecationNotice), m_default(def) {
    m_name        = name;
    m_description = description;
}

const std::type_info* CFontWeightDefinition::underlying() const {
    return &typeid(decltype(m_default));
}

const Config::CFontWeightConfigValueData& CFontWeightDefinition::defaultVal() const {
    return m_default;
}
