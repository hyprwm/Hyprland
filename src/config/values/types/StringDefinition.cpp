#include "StringDefinition.hpp"

using namespace Config::Values;

CStringDefinition::CStringDefinition(const char* name, const char* description, Config::STRING def, SStringDefinitionOptions&& options) :
    IValueDefinition(options.refresh, options.deprecationNotice), m_validator(std::move(options.validator)), m_default(def) {
    m_name        = name;
    m_description = description;
}

const std::type_info* CStringDefinition::underlying() const {
    return &typeid(decltype(m_default));
}

Config::STRING CStringDefinition::defaultVal() const {
    return m_default;
}

std::function<std::expected<void, std::string>(const Config::STRING&)> CStringDefinition::validator() const {
    return m_validator;
}
