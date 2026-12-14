#include "EffectValue.hpp"

#include "../../view/LayerSurface.hpp"
#include "../../view/window/Window.hpp"

using namespace Desktop::Rule;

IWindowEffectValue::IWindowEffectValue(uint16_t idx) : m_idx(idx) {}

uint16_t IWindowEffectValue::idx() const {
    return m_idx;
}

SP<Config::Values::IParsedValue> IWindowEffectValue::parsed(PHLWINDOW window) const {
    if (!window || !m_idx)
        return nullptr;

    const auto& PROPS = window->m_ruleApplicator->m_otherProps.props;
    const auto  IT    = PROPS.find(m_idx);

    if (IT == PROPS.end() || !IT->second)
        return nullptr;

    return IT->second->value.parsed;
}

ILayerEffectValue::ILayerEffectValue(uint16_t idx) : m_idx(idx) {}

uint16_t ILayerEffectValue::idx() const {
    return m_idx;
}

SP<Config::Values::IParsedValue> ILayerEffectValue::parsed(PHLLS layer) const {
    if (!layer || !m_idx)
        return nullptr;

    const auto& PROPS = layer->m_ruleApplicator->m_otherProps.props;
    const auto  IT    = PROPS.find(m_idx);

    if (IT == PROPS.end() || !IT->second)
        return nullptr;

    return IT->second->value.parsed;
}
