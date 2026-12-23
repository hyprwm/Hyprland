#include "LayerLifecycle.hpp"

#include "../desktop/view/LayerSurface.hpp"
#include "../event/EventBus.hpp"
#include "../protocols/platform/shell/LayerShell.hpp"

using namespace Lifecycle;

UP<CLayerLifecycle>& Lifecycle::layerLifecycle() {
    static UP<CLayerLifecycle> p;
    return p;
}

CLayerLifecycle::CLayerLifecycle() {
    m_viewCreated = Event::bus()->m_events.view.create.listen([this](PHLVIEW view) {
        if (view->type() != Desktop::View::VIEW_TYPE_LAYER_SURFACE)
            return;

        const auto LAYER  = dynamicPointerCast<Desktop::View::CLayerSurface>(view);
        auto&      events = LAYER->m_layerSurface->m_events;
        const auto REF    = PHLLSREF{LAYER};

        m_layers.add(view,
                     {
                         events.map.listen([this, REF] {
                             if (const auto LAYER = REF.lock())
                                 map(LAYER);
                         }),
                         events.unmap.listen([this, REF] {
                             if (const auto LAYER = REF.lock())
                                 unmap(LAYER);
                         }),
                         events.destroy.listen([this, REF] {
                             if (const auto LAYER = REF.lock())
                                 destroy(LAYER);

                             m_layers.remove(REF);
                         }),
                     });
    });
}

void CLayerLifecycle::map(PHLLS layer) {
    layer->onMap();
}

void CLayerLifecycle::unmap(PHLLS layer) {
    layer->onUnmap();
}

void CLayerLifecycle::destroy(PHLLS layer) {
    layer->onDestroy();
}
