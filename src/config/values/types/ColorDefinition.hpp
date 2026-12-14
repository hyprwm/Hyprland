#pragma once

#include "IValueDefinition.hpp"

#include "../../ConfigValue.hpp"

namespace Config::Values {
    struct SColorDefinitionOptions {
        Supplementary::PropRefreshBits refresh           = 0;
        const char*                    deprecationNotice = nullptr;
    };

    class CColorDefinition : public IValueDefinition {
      public:
        using valueType   = Config::INTEGER;
        using storageType = Config::INTEGER;

        CColorDefinition(const char* name, const char* description, Config::INTEGER def, SColorDefinitionOptions&& options = {});

        virtual ~CColorDefinition() = default;

        virtual const std::type_info* underlying() const override;

        Config::INTEGER               defaultVal() const;

      private:
        Config::INTEGER m_default = 0;
    };
}
