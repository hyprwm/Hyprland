#pragma once

#include "IValueDefinition.hpp"

#include "../../ConfigValue.hpp"

namespace Config::Values {
    struct SBoolDefinitionOptions {
        Supplementary::PropRefreshBits refresh           = 0;
        const char*                    deprecationNotice = nullptr;
    };

    class CBoolDefinition : public IValueDefinition {
      public:
        using valueType   = Config::BOOL;
        using storageType = Config::BOOL;

        CBoolDefinition(const char* name, const char* description, Config::BOOL def, SBoolDefinitionOptions&& options = {});

        virtual ~CBoolDefinition() = default;

        virtual const std::type_info* underlying() const override;

        Config::BOOL                  defaultVal() const;

      private:
        bool m_default = false;
    };
}
