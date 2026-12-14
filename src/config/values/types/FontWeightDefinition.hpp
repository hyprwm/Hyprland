#pragma once

#include "IValueDefinition.hpp"

#include "../../ConfigValue.hpp"
#include "../../shared/complex/ComplexDataTypes.hpp"

namespace Config::Values {
    struct SFontWeightDefinitionOptions {
        Supplementary::PropRefreshBits refresh           = 0;
        const char*                    deprecationNotice = nullptr;
    };

    class CFontWeightDefinition : public IValueDefinition {
      public:
        using valueType   = Config::CFontWeightConfigValueData;
        using storageType = Config::IComplexConfigValue;

        CFontWeightDefinition(const char* name, const char* description, Config::INTEGER def = 400, SFontWeightDefinitionOptions&& options = {});

        virtual ~CFontWeightDefinition() = default;

        virtual const std::type_info*             underlying() const override;

        const Config::CFontWeightConfigValueData& defaultVal() const;

      private:
        Config::CFontWeightConfigValueData m_default;
    };
}
