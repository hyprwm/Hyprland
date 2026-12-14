#pragma once

#include "IValueDefinition.hpp"

#include "../../ConfigValue.hpp"
#include "../../shared/complex/ComplexDataTypes.hpp"

#include <optional>

namespace Config::Values {
    struct SCssGapDefinitionOptions {
        std::optional<double>          min               = std::nullopt;
        std::optional<double>          max               = std::nullopt;
        Supplementary::PropRefreshBits refresh           = 0;
        const char*                    deprecationNotice = nullptr;
    };

    class CCssGapDefinition : public IValueDefinition {
      public:
        using valueType   = Config::CCssGapData;
        using storageType = Config::IComplexConfigValue;

        CCssGapDefinition(const char* name, const char* description, double def, SCssGapDefinitionOptions&& options = {});

        virtual ~CCssGapDefinition() = default;

        virtual const std::type_info* underlying() const override;

        const Config::CCssGapData&    defaultVal() const;

        const std::optional<double>   m_min, m_max;

      private:
        Config::CCssGapData m_default;
    };
}
