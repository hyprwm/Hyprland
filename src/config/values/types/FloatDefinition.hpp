#pragma once

#include "IValueDefinition.hpp"

#include "../../ConfigValue.hpp"

namespace Config::Values {
    struct SFloatDefinitionOptions {
        std::optional<Config::FLOAT>   min               = std::nullopt;
        std::optional<Config::FLOAT>   max               = std::nullopt;
        Supplementary::PropRefreshBits refresh           = 0;
        const char*                    deprecationNotice = nullptr;
    };

    class CFloatDefinition : public IValueDefinition {
      public:
        using valueType   = Config::FLOAT;
        using storageType = Config::FLOAT;

        CFloatDefinition(const char* name, const char* description, Config::FLOAT def, SFloatDefinitionOptions&& options = {});

        virtual ~CFloatDefinition() = default;

        virtual const std::type_info*      underlying() const override;

        Config::FLOAT                      defaultVal() const;

        const std::optional<Config::FLOAT> m_min, m_max;

      private:
        Config::FLOAT m_default = 0.F;
    };
}
