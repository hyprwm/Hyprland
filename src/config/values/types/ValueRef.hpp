#pragma once

#include "Definitions.hpp"

#include "../../ConfigValue.hpp"

#include <type_traits>
#include <utility>

namespace Config::Values {
    /*
        A live view of a config value. It is created by HyprlandAPI::addConfigValue from a
        config value definition (IValueDefinition) and exposes the current, config-manager
        owned value.

        Definitions only describe a value (name, description, default, bounds). They are the
        thing you register window / layer rule effects with. This class is the other half: it
        cannot be registered as an effect, it only reads the config value.
    */
    template <typename TDefinition>
    class CValueRef {
      public:
        using valueType   = typename TDefinition::valueType;
        using storageType = typename TDefinition::storageType;

        explicit CValueRef(SP<TDefinition> definition) : m_definition(std::move(definition)), m_binding(m_definition->name()) {}

        CValueRef(const CValueRef&)            = delete;
        CValueRef& operator=(const CValueRef&) = delete;

        valueType  value() const {
            if (!m_binding.good())
                return m_definition->defaultVal();

            if constexpr (std::is_same_v<valueType, storageType>)
                return *m_binding;
            else {
                const auto V = dc<const valueType*>(m_binding.ptr());
                return V ? *V : m_definition->defaultVal();
            }
        }

        bool setByUser() const {
            return m_binding.good() && m_binding.setByUser();
        }

        /* the definition this was created from */
        SP<TDefinition> definition() const {
            return m_definition;
        }

      private:
        SP<TDefinition>           m_definition;
        CConfigValue<storageType> m_binding;
    };

    using BoolValue       = CValueRef<CBoolDefinition>;
    using ColorValue      = CValueRef<CColorDefinition>;
    using CornersValue    = CValueRef<CCornersDefinition>;
    using CssGapValue     = CValueRef<CCssGapDefinition>;
    using FloatValue      = CValueRef<CFloatDefinition>;
    using FontWeightValue = CValueRef<CFontWeightDefinition>;
    using GradientValue   = CValueRef<CGradientDefinition>;
    using IntValue        = CValueRef<CIntDefinition>;
    using StringValue     = CValueRef<CStringDefinition>;
    using Vec2Value       = CValueRef<CVec2Definition>;
}
