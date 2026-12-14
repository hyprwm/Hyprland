#pragma once

#include "IValueDefinition.hpp"

#include "../../ConfigValue.hpp"

#include <functional>
#include <expected>

namespace Config::Values {
    struct SStringDefinitionOptions {
        std::function<std::expected<void, std::string>(const Config::STRING&)> validator         = {};
        Supplementary::PropRefreshBits                                         refresh           = 0;
        const char*                                                            deprecationNotice = nullptr;
    };

    class CStringDefinition : public IValueDefinition {
      public:
        using valueType   = Config::STRING;
        using storageType = Config::STRING;

        CStringDefinition(const char* name, const char* description, Config::STRING def, SStringDefinitionOptions&& options = {});

        virtual ~CStringDefinition() = default;

        virtual const std::type_info*                                          underlying() const override;

        Config::STRING                                                         defaultVal() const;
        std::function<std::expected<void, std::string>(const Config::STRING&)> validator() const;

      private:
        std::function<std::expected<void, std::string>(const std::string&)> m_validator;
        Config::STRING                                                      m_default = "[[EMPTY]]";
    };
}
