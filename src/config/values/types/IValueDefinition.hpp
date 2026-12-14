#pragma once

#include <optional>
#include <type_traits>
#include <typeinfo>

#include "../../supplementary/propRefresher/PropRefresher.hpp"

namespace Config::Values {
    /*
        Describes a config value: its name, description, default, bounds and stored type.
        It does not hold the value itself - the config manager does. Definitions are what you
        register as a config value, and what you register window / layer rule effects with.
    */
    class IValueDefinition {
      protected:
        IValueDefinition(Supplementary::PropRefreshBits refreshProps, const char* deprecationNotice = nullptr);

        const char *                         m_name = nullptr, *m_description = nullptr;
        const char*                          m_deprecationNotice = nullptr;

        const Supplementary::PropRefreshBits m_refreshProps = 0;

      public:
        virtual ~IValueDefinition() = default;

        virtual const std::type_info*          underlying() const = 0;
        virtual const char*                    name() const;
        virtual const char*                    description() const;
        virtual Supplementary::PropRefreshBits refreshBits() const;
        virtual std::optional<const char*>     deprecationNotice() const;
    };
};
