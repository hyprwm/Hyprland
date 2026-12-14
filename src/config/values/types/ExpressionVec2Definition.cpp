#include "ExpressionVec2Definition.hpp"

using namespace Config::Values;

CExpressionVec2Definition::CExpressionVec2Definition(const char* name, const char* description, Math::SExpressionVec2 def, SExpressionVec2DefinitionOptions&& options) :
    IValueDefinition(options.refresh, options.deprecationNotice), m_default(std::move(def)) {
    m_name        = name;
    m_description = description;
}

const std::type_info* CExpressionVec2Definition::underlying() const {
    return &typeid(decltype(m_default));
}

const Math::SExpressionVec2& CExpressionVec2Definition::defaultVal() const {
    return m_default;
}
