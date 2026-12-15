#include "LayerState.hpp"
#include "../../event/EventBus.hpp"
#include "../view/LayerSurface.hpp"

#include <algorithm>

using namespace Desktop;

CLayerState::CLayerState() {
    m_listeners.viewCreate = Event::bus()->m_events.view.create.listen([this](PHLVIEW view) {
        const auto LAYER = View::CLayerSurface::fromView(view);
        if (!LAYER)
            return;

        m_layers.emplace_back(LAYER);
    });
}

const std::vector<PHLLS>& CLayerState::layers() const {
    return m_layers;
}

void CLayerState::removeSafe(PHLLS ls) {
    std::erase_if(m_layers, [&ls](auto& el) { return !el || el == ls; });
}

void CLayerState::clear() {
    m_layers.clear();
}

void CLayerState::clearAboveFullscreen(PHLMONITORREF monitor) {
    for (auto const& ls : m_layers) {
        if (ls->m_monitor != monitor)
            continue;

        ls->m_flags &= ~View::LAYER_FLAG_ABOVE_FULLSCREEN;
    }
}

UP<CLayerState>& Desktop::layerState() {
    static UP<CLayerState> state;
    return state;
}
