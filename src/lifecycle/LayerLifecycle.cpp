#include "LayerLifecycle.hpp"

#include "../desktop/view/LayerSurface.hpp"
#include "../event/EventBus.hpp"
#include "../protocols/platform/shell/LayerShell.hpp"
#include "../protocols/platform/core/Compositor.hpp"
#include "../desktop/view/LayerArrangement.hpp"
#include "../desktop/state/FocusState.hpp"
#include "../desktop/state/FadingOutState.hpp"
#include "../desktop/state/LayerState.hpp"
#include "../desktop/state/LayerFadeout.hpp"
#include "../seat/SeatManager.hpp"
#include "../input/InputManager.hpp"
#include "../render/Renderer.hpp"
#include "../output/Monitor.hpp"
#include "../output/Damage.hpp"
#include "../config/ConfigValue.hpp"
#include "../config/shared/animation/AnimationTree.hpp"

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
    mapBegin(layer);

    // fix if it changed its mon
    const auto PMONITOR = layer->m_monitor.lock();

    if (!PMONITOR)
        return;

    mapPlace(layer, PMONITOR);
    mapFocus(layer);
    mapAnimateIn(layer, PMONITOR);
}

void CLayerLifecycle::unmap(PHLLS layer) {
    if (!unmapBegin(layer))
        return;

    unmapAnimateOut(layer);

    const auto PMONITOR = layer->m_monitor.lock();

    if (!PMONITOR)
        return;

    unmapRefocus(layer, PMONITOR);
    unmapFinish(layer, PMONITOR);
}

void CLayerLifecycle::destroy(PHLLS layer) {
    LOG(Log::DEBUG, "LayerSurface {:x} destroyed", rc<uintptr_t>(layer->m_layerSurface.get()));

    const auto SELF     = layer;
    const auto PMONITOR = layer->m_monitor.lock();

    if (!PMONITOR)
        LOG(Log::WARN, "Layersurface destroyed on an invalid monitor (removed?)");

    if (layer->m_mapped) {
        LOG(Log::DEBUG, "Forcing an unmap of a LS that did a straight destroy!");
        unmap(layer);
    }

    layer->resetPopupHead();
    layer->resetSubsurfaceHead();

    layer->m_flags |= Desktop::View::LAYER_FLAG_DEAD;

    // rearrange to fix the reserved areas
    if (PMONITOR) {
        Desktop::View::arrangeLayersForMonitor(PMONITOR->m_id);
        PMONITOR->m_scheduledRecalc = true;

        // and damage
        CBox geomFixed = {layer->m_geometry.x + PMONITOR->m_position.x, layer->m_geometry.y + PMONITOR->m_position.y, layer->m_geometry.width, layer->m_geometry.height};
        Monitor::Damage::box(geomFixed);
    }

    layer->m_layerSurface.reset();
    if (layer->m_wlSurface)
        layer->m_wlSurface->unassign();

    layer->m_listeners.commit.reset();
    layer->m_listeners.newPopup.reset();

    Desktop::layerState()->removeSafe(SELF);
}

void CLayerLifecycle::mapBegin(PHLLS layer) {
    LOG(Log::DEBUG, "LayerSurface {:x} mapped", rc<uintptr_t>(layer->m_layerSurface.get()));

    layer->m_mapped                = true;
    layer->m_keyboardInteractivity = layer->m_layerSurface->m_current.keyboardInteractivity;

    layer->m_ruleApplicator->propertiesChanged(Desktop::Rule::RULE_PROP_ALL);

    layer->m_layerSurface->m_surface->map();
}

void CLayerLifecycle::mapPlace(PHLLS layer, PHLMONITOR PMONITOR) {
    static auto PALLOWNEWTOPOVERFULLSCREEN = CConfigValue<Config::BOOL>("layers:allow_new_top_layers_over_existing_fullscreen");

    // if PALLOWNEWTOPOVERFULLSCREEN = true: guard against making top layer elements, like bars, visible ontop of fullscreen
    // Monitor only recognises a window as FS if it is FSMODE_FULLSCREEN so that's guaranteed here
    if ((layer->m_layer >= ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY) || (layer->m_layer == ZWLR_LAYER_SHELL_V1_LAYER_TOP && (*PALLOWNEWTOPOVERFULLSCREEN)))
        layer->m_flags |= Desktop::View::LAYER_FLAG_ABOVE_FULLSCREEN;
    else
        layer->m_flags &= ~Desktop::View::LAYER_FLAG_ABOVE_FULLSCREEN;

    PMONITOR->m_scheduledRecalc = true;

    Desktop::View::arrangeLayersForMonitor(PMONITOR->m_id);

    layer->m_wlSurface->resource()->enter(PMONITOR->m_self.lock());
}

void CLayerLifecycle::mapFocus(PHLLS layer) {
    const bool KEYBOARD_EXCLUSIVE = layer->m_layerSurface->m_current.keyboardInteractivity == ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE;

    if (KEYBOARD_EXCLUSIVE)
        Input::mgr()->addExclusiveKeyboardLayer(layer->m_self);

    const bool GRABS_KEYBOARD = KEYBOARD_EXCLUSIVE ||
        (layer->m_layerSurface->m_current.keyboardInteractivity != ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE &&
         // don't focus if constrained
         (Seat::mgr()->m_mouse.expired() || !Input::mgr()->isConstrained()));

    if (GRABS_KEYBOARD) {
        // TODO: use the new superb really very cool grab
        if (Seat::mgr()->m_seatGrab && !Seat::mgr()->m_seatGrab->accepts(layer->m_wlSurface->resource()))
            Seat::mgr()->setGrab(nullptr);

        layer->takeKeyboardFocus();
    }

    // update pointer focus
    Input::mgr()->refocusPointer();
}

void CLayerLifecycle::mapAnimateIn(PHLLS layer, PHLMONITOR PMONITOR) {
    layer->m_position = Vector2D(layer->m_geometry.x, layer->m_geometry.y);

    CBox geomFixed = {layer->m_geometry.x + PMONITOR->m_position.x, layer->m_geometry.y + PMONITOR->m_position.y, layer->m_geometry.width, layer->m_geometry.height};
    Monitor::Damage::box(geomFixed);

    layer->m_realPosition->setConfig(Config::animationTree()->getAnimationPropertyConfig("layersIn"));
    layer->m_realSize->setConfig(Config::animationTree()->getAnimationPropertyConfig("layersIn"));
    layer->m_alpha.get(Desktop::View::LS_ALPHA_FADE)->setConfig(Config::animationTree()->getAnimationPropertyConfig("fadeLayersIn"));

    // Only top layers should be hidden by a fullscreen window.
    if (!layer->isHiddenByFullscreen(PMONITOR))
        layer->m_animationController.apply(layer->m_animationController.animateIn());

    Event::bus()->m_events.layer.opened.emit(layer);

    layer->updateSurfaceScaleTransformDetails();
}

bool CLayerLifecycle::unmapBegin(PHLLS layer) {
    LOG(Log::DEBUG, "LayerSurface {:x} unmapped", rc<uintptr_t>(layer->m_layerSurface.get()));

    Event::bus()->m_events.layer.closed.emit(layer);

    Input::mgr()->removeExclusiveKeyboardLayer(layer->m_self);

    if (!layer->m_monitor) {
        LOG(Log::WARN, "Layersurface unmapping on invalid monitor (removed?) ignoring.");

        layer->m_mapped = false;
        if (layer->m_layerSurface && layer->m_layerSurface->m_surface)
            layer->m_layerSurface->m_surface->unmap();

        return false;
    }

    return true;
}

void CLayerLifecycle::unmapAnimateOut(PHLLS layer) {
    // end any pending animations so that snapshot has right dimensions
    layer->m_realPosition->warp();
    layer->m_realSize->warp();

    // make a snapshot and start fade
    const auto SNAPSHOT    = !layer->m_ruleApplicator->noanim().valueOrDefault() ? Render::renderer()->makeSnapshotFB(layer) : nullptr;
    const auto SOURCEALPHA = layer->m_alpha.getTotal();

    // FIXME: this shouldn't be needed but it is because style is decided by the fuckin anim from this
    layer->m_realPosition->setConfig(Config::animationTree()->getAnimationPropertyConfig("layersOut"));
    layer->m_realSize->setConfig(Config::animationTree()->getAnimationPropertyConfig("layersOut"));
    layer->m_alpha.get(Desktop::View::LS_ALPHA_FADE)->setConfig(Config::animationTree()->getAnimationPropertyConfig("fadeLayersOut"));

    Desktop::fadingOutState()->add(Desktop::CLayerFadeout::create(layer, SNAPSHOT, SOURCEALPHA));

    layer->m_mapped = false;
    if (layer->m_layerSurface && layer->m_layerSurface->m_surface)
        layer->m_layerSurface->m_surface->unmap();
}

void CLayerLifecycle::unmapRefocus(PHLLS layer, PHLMONITOR PMONITOR) {
    const bool WASLASTFOCUS = Seat::mgr()->state().keyboardFocus == layer->m_wlSurface->resource() || Seat::mgr()->state().pointerFocus == layer->m_wlSurface->resource();

    // refocus if needed
    //                                vvvvvvvvvvvvv if there is a last focus and the last focus is not keyboard focusable, fallback to window
    if (WASLASTFOCUS ||
        (Desktop::focusState()->surface() && Desktop::focusState()->surface()->m_hlSurface && !Desktop::focusState()->surface()->m_hlSurface->keyboardFocusable())) {
        if (!Input::mgr()->refocusLastWindow(PMONITOR))
            Input::mgr()->refocus();
    } else if (Desktop::focusState()->surface() && Desktop::focusState()->surface() != layer->m_wlSurface->resource())
        Seat::mgr()->setKeyboardFocus(Desktop::focusState()->surface());
}

void CLayerLifecycle::unmapFinish(PHLLS layer, PHLMONITOR PMONITOR) {
    CBox geomFixed = {layer->m_geometry.x + PMONITOR->m_position.x, layer->m_geometry.y + PMONITOR->m_position.y, layer->m_geometry.width, layer->m_geometry.height};
    Monitor::Damage::box(geomFixed);

    geomFixed = {layer->m_geometry.x + sc<int>(PMONITOR->m_position.x), layer->m_geometry.y + sc<int>(PMONITOR->m_position.y),
                 sc<int>(layer->m_layerSurface->m_surface->m_current.size.x), sc<int>(layer->m_layerSurface->m_surface->m_current.size.y)};
    Monitor::Damage::box(geomFixed);

    Input::mgr()->simulateMouseMovement();

    Desktop::View::arrangeLayersForMonitor(PMONITOR->m_id);
}
