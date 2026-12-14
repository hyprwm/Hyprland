#pragma once

#include "IValueDefinition.hpp"

#include "../../ConfigValue.hpp"

#include <optional>
#include <unordered_map>
#include <string>

namespace Config::Values {
    struct SIntDefinitionOptions {
        std::optional<Config::INTEGER>                                  min               = std::nullopt;
        std::optional<Config::INTEGER>                                  max               = std::nullopt;
        std::optional<std::unordered_map<std::string, Config::INTEGER>> map               = std::nullopt;
        Supplementary::PropRefreshBits                                  refresh           = 0;
        const char*                                                     deprecationNotice = nullptr;
    };

    class CIntDefinition : public IValueDefinition {
      public:
        using valueType   = Config::INTEGER;
        using storageType = Config::INTEGER;

        CIntDefinition(const char* name, const char* description, Config::INTEGER def, SIntDefinitionOptions&& options = {});

        virtual ~CIntDefinition() = default;

        virtual const std::type_info*                                         underlying() const override;

        Config::INTEGER                                                       defaultVal() const;

        const std::optional<Config::INTEGER>                                  m_min, m_max;
        const std::optional<std::unordered_map<std::string, Config::INTEGER>> m_map;

      private:
        Config::INTEGER m_default = 0;
    };
}
