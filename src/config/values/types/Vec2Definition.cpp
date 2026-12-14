#include "Vec2Definition.hpp"

using namespace Config::Values;

CVec2Definition::CVec2Definition(const char* name, const char* description, Config::VEC2 def, SVec2DefinitionOptions&& options) :
    IValueDefinition(options.refresh, options.deprecationNotice), m_validator(std::move(options.validator)), m_default(def) {
    m_name        = name;
    m_description = description;
}

const std::type_info* CVec2Definition::underlying() const {
    return &typeid(decltype(m_default));
}

Config::VEC2 CVec2Definition::defaultVal() const {
    return m_default;
}

std::function<std::expected<void, std::string>(const Config::VEC2&)> CVec2Definition::validator() const {
    return m_validator;
}
