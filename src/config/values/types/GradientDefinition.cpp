#include "GradientDefinition.hpp"

using namespace Config::Values;

CGradientDefinition::CGradientDefinition(const char* name, const char* description, CHyprColor def, SGradientDefinitionOptions&& options) :
    IValueDefinition(options.refresh, options.deprecationNotice), m_default(def), m_supportsWholeMonitor(options.supportsWholeMonitor) {
    m_name        = name;
    m_description = description;
}

const std::type_info* CGradientDefinition::underlying() const {
    return &typeid(decltype(m_default));
}

const Config::CGradientValueData& CGradientDefinition::defaultVal() const {
    return m_default;
}

bool CGradientDefinition::supportsWholeMonitor() const {
    return m_supportsWholeMonitor;
}
