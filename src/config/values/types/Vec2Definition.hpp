#pragma once

#include "IValueDefinition.hpp"

#include "../../ConfigValue.hpp"

#include <functional>
#include <expected>

namespace Config::Values {
    struct SVec2DefinitionOptions {
        std::function<std::expected<void, std::string>(const Config::VEC2&)> validator         = {};
        Supplementary::PropRefreshBits                                       refresh           = 0;
        const char*                                                          deprecationNotice = nullptr;
    };

    class CVec2Definition : public IValueDefinition {
      public:
        using valueType   = Config::VEC2;
        using storageType = Config::VEC2;

        CVec2Definition(const char* name, const char* description, Config::VEC2 def, SVec2DefinitionOptions&& options = {});

        virtual ~CVec2Definition() = default;

        virtual const std::type_info*                                        underlying() const override;

        Config::VEC2                                                         defaultVal() const;
        std::function<std::expected<void, std::string>(const Config::VEC2&)> validator() const;

      private:
        std::function<std::expected<void, std::string>(const Config::VEC2&)> m_validator;
        Config::VEC2                                                         m_default = {};
    };
}
