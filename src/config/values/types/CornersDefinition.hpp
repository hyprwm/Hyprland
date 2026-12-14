#pragma once

#include "IValueDefinition.hpp"
#include "../../ConfigValue.hpp"
#include "../../shared/complex/CornersData.hpp"

#include <optional>

namespace Config::Values {
    struct SCornersDefinitionOptions {
        std::optional<int64_t>         min               = std::nullopt;
        std::optional<int64_t>         max               = std::nullopt;
        Supplementary::PropRefreshBits refresh           = 0;
        const char*                    deprecationNotice = nullptr;
    };

    class CCornersDefinition : public IValueDefinition {
      public:
        using valueType   = Config::CCornersData;
        using storageType = Config::IComplexConfigValue;

        CCornersDefinition(const char* name, const char* description, Config::INTEGER def, SCornersDefinitionOptions&& options = {});

        const std::type_info*        underlying() const override;

        const CCornersData&          defaultVal() const;

        const std::optional<int64_t> m_min, m_max;

      private:
        CCornersData m_default;
    };
}
