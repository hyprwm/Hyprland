#pragma once

#include "../../DesktopTypes.hpp"
#include "../../../config/values/types/Definitions.hpp"
#include "../../../config/values/types/IParsedValue.hpp"
#include "../../../helpers/memory/Memory.hpp"

#include <cstdint>
#include <optional>

namespace Desktop::Rule {
    /*
        Handle to a dynamically registered window rule effect.

        The values themselves stay owned by the window's rule applicator, so that
        rule application, propMask invalidation and window destruction keep working
        exactly as they do for built-in effects. This handle is only a typed,
        bounds-checked accessor.
    */
    class IWindowEffectValue {
      public:
        virtual ~IWindowEffectValue() = default;

        /* index of this effect in the window rule effect container. 0 means invalid. */
        uint16_t idx() const;

        /* the parsed value of this effect for the window, or nullptr if no rule sets it */
        SP<Config::Values::IParsedValue> parsed(PHLWINDOW window) const;

      protected:
        explicit IWindowEffectValue(uint16_t idx);

      private:
        uint16_t m_idx = 0;
    };

    /*
        Typed handle to a dynamically registered window rule effect.

        The value type follows the definition the effect was registered with, so a
        handle registered from a CStringDefinition reads std::string, one registered
        from a CCssGapDefinition reads Config::CCssGapData, and so on.
    */
    template <typename TDefinition>
    class CWindowEffectValue : public IWindowEffectValue {
      public:
        using valueType = typename TDefinition::valueType;

        explicit CWindowEffectValue(uint16_t idx) : IWindowEffectValue(idx) {}

        /* typed value of this effect for the window. nullopt if unset or of a different type. */
        std::optional<valueType> value(PHLWINDOW window) const {
            const auto PARSED = parsed(window);
            return PARSED ? PARSED->get<valueType>() : std::nullopt;
        }
    };

    /*
        Handle to a dynamically registered layer rule effect.
        See IWindowEffectValue; layer rule effects work the same way.
    */
    class ILayerEffectValue {
      public:
        virtual ~ILayerEffectValue() = default;

        uint16_t                         idx() const;

        SP<Config::Values::IParsedValue> parsed(PHLLS layer) const;

      protected:
        explicit ILayerEffectValue(uint16_t idx);

      private:
        uint16_t m_idx = 0;
    };

    /*
        Typed handle to a dynamically registered layer rule effect.
        See CWindowEffectValue.
    */
    template <typename TDefinition>
    class CLayerEffectValue : public ILayerEffectValue {
      public:
        using valueType = typename TDefinition::valueType;

        explicit CLayerEffectValue(uint16_t idx) : ILayerEffectValue(idx) {}

        std::optional<valueType> value(PHLLS layer) const {
            const auto PARSED = parsed(layer);
            return PARSED ? PARSED->get<valueType>() : std::nullopt;
        }
    };

    /*
        Typed window rule effect handles, mirroring Config::Values.
    */
    namespace Values {
        using BoolValue       = CWindowEffectValue<Config::Values::CBoolDefinition>;
        using ColorValue      = CWindowEffectValue<Config::Values::CColorDefinition>;
        using CornersValue    = CWindowEffectValue<Config::Values::CCornersDefinition>;
        using CssGapValue     = CWindowEffectValue<Config::Values::CCssGapDefinition>;
        using FloatValue      = CWindowEffectValue<Config::Values::CFloatDefinition>;
        using FontWeightValue = CWindowEffectValue<Config::Values::CFontWeightDefinition>;
        using GradientValue   = CWindowEffectValue<Config::Values::CGradientDefinition>;
        using IntValue        = CWindowEffectValue<Config::Values::CIntDefinition>;
        using StringValue     = CWindowEffectValue<Config::Values::CStringDefinition>;
        using Vec2Value       = CWindowEffectValue<Config::Values::CVec2Definition>;
    }

    /*
        Typed layer rule effect handles, mirroring Config::Values.
    */
    namespace LayerValues {
        using BoolValue       = CLayerEffectValue<Config::Values::CBoolDefinition>;
        using ColorValue      = CLayerEffectValue<Config::Values::CColorDefinition>;
        using CornersValue    = CLayerEffectValue<Config::Values::CCornersDefinition>;
        using CssGapValue     = CLayerEffectValue<Config::Values::CCssGapDefinition>;
        using FloatValue      = CLayerEffectValue<Config::Values::CFloatDefinition>;
        using FontWeightValue = CLayerEffectValue<Config::Values::CFontWeightDefinition>;
        using GradientValue   = CLayerEffectValue<Config::Values::CGradientDefinition>;
        using IntValue        = CLayerEffectValue<Config::Values::CIntDefinition>;
        using StringValue     = CLayerEffectValue<Config::Values::CStringDefinition>;
        using Vec2Value       = CLayerEffectValue<Config::Values::CVec2Definition>;
    }
}
