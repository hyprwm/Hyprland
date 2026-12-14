#pragma once

#include "IValueDefinition.hpp"

#include "../../../helpers/math/Expression.hpp"

namespace Config::Values {
    struct SExpressionVec2DefinitionOptions {
        Supplementary::PropRefreshBits refresh           = 0;
        const char*                    deprecationNotice = nullptr;
    };

    class CExpressionVec2Definition : public IValueDefinition {
      public:
        using valueType   = Math::SExpressionVec2;
        using storageType = Math::SExpressionVec2;

        CExpressionVec2Definition(const char* name, const char* description, Math::SExpressionVec2 def = {}, SExpressionVec2DefinitionOptions&& options = {});

        virtual ~CExpressionVec2Definition() = default;

        virtual const std::type_info* underlying() const override;

        const Math::SExpressionVec2&  defaultVal() const;

      private:
        Math::SExpressionVec2 m_default;
    };
}
