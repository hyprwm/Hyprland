#pragma once

#include "IValueDefinition.hpp"

#include "../../ConfigValue.hpp"
#include "../../shared/complex/ComplexDataTypes.hpp"

namespace Config::Values {
    struct SGradientDefinitionOptions {
        Supplementary::PropRefreshBits refresh              = 0;
        const char*                    deprecationNotice    = nullptr;
        bool                           supportsWholeMonitor = false;
    };

    class CGradientDefinition : public IValueDefinition {
      public:
        using valueType   = Config::CGradientValueData;
        using storageType = Config::IComplexConfigValue;

        CGradientDefinition(const char* name, const char* description, CHyprColor def, SGradientDefinitionOptions&& options = {});

        virtual ~CGradientDefinition() = default;

        virtual const std::type_info*     underlying() const override;

        const Config::CGradientValueData& defaultVal() const;
        bool                              supportsWholeMonitor() const;

      private:
        Config::CGradientValueData m_default;
        bool                       m_supportsWholeMonitor = false;
    };
}
