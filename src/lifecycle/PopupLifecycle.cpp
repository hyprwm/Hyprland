#include "PopupLifecycle.hpp"

#include "../desktop/view/Popup.hpp"
#include "../desktop/view/popup/PopupBackend.hpp"
#include "../desktop/view/LayerSurface.hpp"
#include "../desktop/view/Subsurface.hpp"
#include "../desktop/state/FadingOutState.hpp"
#include "../desktop/state/PopupFadeout.hpp"
#include "../event/EventBus.hpp"
#include "../protocols/platform/core/Compositor.hpp"
#include "../seat/SeatManager.hpp"
#include "../input/InputManager.hpp"
#include "../render/Renderer.hpp"
#include "../render/scene/SceneSelection.hpp"
#include "../output/Monitor.hpp"
#include "../output/Damage.hpp"
#include "../state/MonitorState.hpp"
#include "../config/shared/animation/AnimationTree.hpp"
#include "../../protocols/wlr-layer-shell-unstable-v1.hpp"

#include <algorithm>

using namespace Lifecycle;

UP<CPopupLifecycle>& Lifecycle::popupLifecycle() {
    static UP<CPopupLifecycle> p;
    return p;
}

CPopupLifecycle::CPopupLifecycle() {
    m_viewCreated = Event::bus()->m_events.view.create.listen([this](PHLVIEW view) {
        const auto POPUP = Desktop::View::CPopup::fromView(view);

        // head nodes have no backend, they never map
        if (!POPUP || !POPUP->m_backend)
            return;

        auto&      events = POPUP->m_backend->m_events;
        const auto REF    = WP<Desktop::View::CPopup>{POPUP};

        m_popups.add(view,
                     {
                         events.map.listen([this, REF] {
                             if (const auto POPUP = REF.lock())
                                 map(POPUP);
                         }),
                         events.unmap.listen([this, REF] {
                             if (const auto POPUP = REF.lock())
                                 unmap(POPUP);
                         }),
                         events.dismissed.listen([this, REF] {
                             if (const auto POPUP = REF.lock())
                                 unmap(POPUP);
                         }),
                         events.destroy.listen([this, REF] {
                             if (const auto POPUP = REF.lock())
                                 destroy(POPUP);
                         }),
                         POPUP->m_events.orphaned.listen([this, REF] {
                             if (const auto POPUP = REF.lock())
                                 destroy(POPUP);
                         }),
                     });
    });
}

void CPopupLifecycle::map(SP<Desktop::View::CPopup> popup) {
    if (!mapBegin(popup))
        return;

    const auto COORDS   = popup->coordsGlobal();
    const auto PMONITOR = State::monitorState()->query().vec(COORDS).run();

    mapDamage(popup, COORDS);
    mapRefocusPointer();
    mapAttach(popup, PMONITOR);
    mapAnimateIn(popup);
}

void CPopupLifecycle::unmap(SP<Desktop::View::CPopup> popup) {
    if (!unmapBegin(popup))
        return;

    unmapDamage(popup);
    unmapAnimateOut(popup);
    unmapMarkUnmapped(popup);
    unmapDamageChildren(popup);
    unmapRefocusPointer(popup);
}

void CPopupLifecycle::destroy(SP<Desktop::View::CPopup> popup) {
    m_popups.remove(popup);

    popup->m_inert = true;

    popup->invalidateTreeExtentsCache();

    if (!popup->m_parent)
        return; // head node

    popup->resetSubsurfaceHead();
    popup->m_children.clear();
    popup->m_wlSurface.reset();

    popup->m_listeners.commit.reset();
    popup->m_listeners.newPopup.reset();

    popup->fullyDestroy();
}

bool CPopupLifecycle::mapBegin(SP<Desktop::View::CPopup> popup) {
    if (popup->m_mapped)
        return false;

    popup->m_mapped   = true;
    popup->m_lastSize = popup->m_backend->surfaceSize();
    return true;
}

void CPopupLifecycle::mapDamage(SP<Desktop::View::CPopup> popup, const Vector2D& coords) {
    CBox box = popup->m_wlSurface->resource()->extends();
    box.translate(coords).expand(4);
    Monitor::Damage::box(box);

    popup->m_lastPos = popup->coordsRelativeToParent();

    popup->invalidateTreeExtentsCache();
}

void CPopupLifecycle::mapRefocusPointer() {
    Input::mgr()->simulateMouseMovement();
}

void CPopupLifecycle::mapAttach(SP<Desktop::View::CPopup> popup, PHLMONITOR monitor) {
    popup->setSubsurfaceHead(Desktop::View::CSubsurface::create(popup->m_self));

    //unconstrain();
    popup->sendScale();
    popup->m_wlSurface->resource()->breadthfirst([monitor](SP<CWLSurfaceResource> s, const Vector2D& offset, void* d) { s->enter(monitor->m_self.lock()); }, nullptr);

    if (!popup->m_layerOwner.expired() && popup->m_layerOwner->m_layer < ZWLR_LAYER_SHELL_V1_LAYER_TOP) {
        if (popup->m_layerOwner->m_monitor)
            popup->m_layerOwner->m_monitor->m_blurFBDirty = true;
    }
}

void CPopupLifecycle::mapAnimateIn(SP<Desktop::View::CPopup> popup) {
    popup->m_alpha.get(Desktop::View::POPUP_ALPHA_FADE)->setConfig(Config::animationTree()->getAnimationPropertyConfig("fadePopupsIn"));
    popup->m_alpha.get(Desktop::View::POPUP_ALPHA_FADE)->setValueAndWarp(0.F);
    *popup->m_alpha.get(Desktop::View::POPUP_ALPHA_FADE) = 1.F;

    LOG(Log::DEBUG, "popup {:x}: mapped", rc<uintptr_t>(popup.get()));
}

bool CPopupLifecycle::unmapBegin(SP<Desktop::View::CPopup> popup) {
    if (!popup->m_mapped)
        return false;

    if (!popup->m_backend || !popup->m_backend->valid()) {
        LOG(Log::ERR, "CPopup: orphaned (no surface/resource) and unmaps??");
        destroy(popup);
        return false;
    }

    LOG(Log::DEBUG, "popup {:x}: unmapped", rc<uintptr_t>(popup.get()));
    return true;
}

void CPopupLifecycle::unmapDamage(SP<Desktop::View::CPopup> popup) {
    // if the popup committed a different size right now, we also need to damage the old size.
    const auto     SURFACE_SIZE    = popup->m_backend->surfaceSize();
    const Vector2D MAX_DAMAGE_SIZE = {std::max(popup->m_lastSize.x, SURFACE_SIZE.x), std::max(popup->m_lastSize.y, SURFACE_SIZE.y)};

    popup->m_lastSize = SURFACE_SIZE;
    popup->m_lastPos  = popup->coordsRelativeToParent();

    popup->invalidateTreeExtentsCache();

    const auto COORDS = popup->coordsGlobal();

    CBox       box = popup->m_wlSurface->resource()->extends();
    box.translate(COORDS).expand(4);
    Monitor::Damage::box(box);

    // damage the last popup's explicit max size as well
    box = CBox{COORDS, MAX_DAMAGE_SIZE}.expand(4);
    Monitor::Damage::box(box);

    popup->m_lastSize = MAX_DAMAGE_SIZE;
}

void CPopupLifecycle::unmapAnimateOut(SP<Desktop::View::CPopup> popup) {
    const auto SNAPSHOT           = Render::renderer()->makeSnapshotFB(popup->m_self);
    const auto WORKSPACE_SNAPSHOT = Render::renderer()->makeSnapshotFB(popup->m_self, Render::eSceneMode::WORKSPACE_WINDOWS);
    const auto SOURCEALPHA        = popup->m_alpha.get(Desktop::View::POPUP_ALPHA_FADE)->value();

    popup->m_alpha.get(Desktop::View::POPUP_ALPHA_FADE)->setConfig(Config::animationTree()->getAnimationPropertyConfig("fadePopupsOut"));
    popup->m_alpha.get(Desktop::View::POPUP_ALPHA_FADE)->setValueAndWarp(1.F);
    *popup->m_alpha.get(Desktop::View::POPUP_ALPHA_FADE) = 0.F;

    Desktop::fadingOutState()->add(Desktop::CPopupFadeout::create(popup, SNAPSHOT, SOURCEALPHA, WORKSPACE_SNAPSHOT));
}

void CPopupLifecycle::unmapMarkUnmapped(SP<Desktop::View::CPopup> popup) {
    popup->m_mapped = false;

    popup->resetSubsurfaceHead();

    if (!popup->m_layerOwner.expired() && popup->m_layerOwner->m_layer < ZWLR_LAYER_SHELL_V1_LAYER_TOP) {
        if (popup->m_layerOwner->m_monitor)
            popup->m_layerOwner->m_monitor->m_blurFBDirty = true;
    }
}

void CPopupLifecycle::unmapDamageChildren(SP<Desktop::View::CPopup> popup) {
    popup->breadthfirst(
        [](WP<Desktop::View::CPopup> p, void* data) {
            if (!p->m_backend)
                return;

            auto box = CBox{p->coordsGlobal(), p->size()};
            Monitor::Damage::box(box);
        },
        nullptr);
}

void CPopupLifecycle::unmapRefocusPointer(SP<Desktop::View::CPopup> popup) {
    if (Seat::mgr()->pointerFocusInTree(popup->m_wlSurface->resource()))
        Input::mgr()->refocusPointer();
}
