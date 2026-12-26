#include "LayerSurface.hpp"
#include "../state/FocusState.hpp"
#include "../state/FadingOutState.hpp"
#include "../state/LayerState.hpp"
#include "../state/LayerFadeout.hpp"
#include "../../protocols/LayerShell.hpp"
#include "../../protocols/core/Compositor.hpp"
#include "../../seat/SeatManager.hpp"
#include "../../animation/AnimationManager.hpp"
#include "../../render/Renderer.hpp"
#include "../../config/shared/animation/AnimationTree.hpp"
#include "../../config/ConfigValue.hpp"
#include "../../output/Monitor.hpp"
#include "../../input/InputManager.hpp"
#include "../../ipc/s2/S2.hpp"
#include "../../fullscreen/FullscreenController.hpp"
#include "../../event/EventBus.hpp"
#include "../../state/MonitorState.hpp"
#include "popup/WaylandPopupBackend.hpp"
#include "Popup.hpp"
#include "../../output/Damage.hpp"
#include "LayerArrangement.hpp"

using namespace Desktop;
using namespace Desktop::View;

static void damageLayerChildren(const PHLLS& layer) {
    if (!layer)
        return;

    if (const auto POPUP_HEAD = layer->popupHead()) {
        POPUP_HEAD->breadthfirst(
            [](SP<CPopup> p, void*) {
                if (p && p->mapped())
                    Monitor::Damage::box(p->geometricBox(IGeometric::GEOMETRIC_CURRENT));
            },
            nullptr);
    }

    if (const auto SUBSURFACE_HEAD = layer->subsurfaceHead())
        SUBSURFACE_HEAD->recheckDamageForSubsurfaces();
}

PHLLS CLayerSurface::create(SP<CLayerShellResource> resource) {
    PHLLS pLS = SP<CLayerSurface>(new CLayerSurface(resource));

    auto  pMonitor = resource->m_monitor.empty() ? Desktop::focusState()->monitor() : State::monitorState()->query().name(resource->m_monitor).run();

    pLS->m_wlSurface->assign(resource->m_surface.lock(), pLS);

    pLS->m_ruleApplicator = makeUnique<Desktop::Rule::CLayerRuleApplicator>(pLS);
    pLS->m_self           = pLS;
    pLS->m_namespace      = resource->m_layerNamespace;
    pLS->m_layer          = std::clamp(resource->m_current.layer, ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY);
    pLS->setPopupHead(CPopup::create(pLS));
    pLS->setSubsurfaceHead(CSubsurface::create(pLS));

    Animation::mgr()->createAnimation(0.f, pLS->m_alpha.get(LS_ALPHA_FADE), Config::animationTree()->getAnimationPropertyConfig("fadeLayersIn"), pLS, AVARDAMAGE_ENTIRE);
    Animation::mgr()->createAnimation(Vector2D(0, 0), pLS->positionAnimation(), Config::animationTree()->getAnimationPropertyConfig("layersIn"), pLS, AVARDAMAGE_ENTIRE);
    Animation::mgr()->createAnimation(Vector2D(0, 0), pLS->sizeAnimation(), Config::animationTree()->getAnimationPropertyConfig("layersIn"), pLS, AVARDAMAGE_ENTIRE);

    pLS->registerCallbacks();

    pLS->initView(pLS, VIEW_TYPE_LAYER_SURFACE);

    if (!pMonitor) {
        LOG(Log::DEBUG, "LayerSurface {:x} (namespace {} layer {}) created on NO MONITOR ?!", rc<uintptr_t>(resource.get()), resource->m_layerNamespace, sc<int>(pLS->m_layer));

        return pLS;
    }

    if (pMonitor->m_mirrorOf)
        pMonitor = State::monitorState()->monitors().front();

    pLS->m_monitor = pMonitor;
    pMonitor->m_layerSurfaceLayers[resource->m_current.layer].emplace_back(pLS);

    LOG(Log::DEBUG, "LayerSurface {:x} (namespace {} layer {}) created on monitor {}", rc<uintptr_t>(resource.get()), resource->m_layerNamespace, sc<int>(pLS->m_layer),
        pMonitor->m_name);

    return pLS;
}

PHLLS CLayerSurface::fromView(SP<IView> v) {
    if (!v || v->type() != VIEW_TYPE_LAYER_SURFACE)
        return nullptr;
    return dynamicPointerCast<CLayerSurface>(v);
}

void CLayerSurface::registerCallbacks() {
    m_alpha.get(LS_ALPHA_FADE)->setUpdateCallback([this](auto) {
        if (m_ruleApplicator->dimAround().valueOrDefault() && m_monitor)
            Monitor::Damage::monitor(m_monitor.lock());
    });
}

CLayerSurface::CLayerSurface(SP<CLayerShellResource> resource_) : IView(CWLSurface::create()), m_layerSurface(resource_), m_animationController(this), m_alpha(LS_ALPHA_LAST) {
    m_listeners.commit   = m_layerSurface->m_events.commit.listen([this] { onCommit(); });
    m_listeners.map      = m_layerSurface->m_events.map.listen([this] { onMap(); });
    m_listeners.unmap    = m_layerSurface->m_events.unmap.listen([this] { onUnmap(); });
    m_listeners.destroy  = m_layerSurface->m_events.destroy.listen([this] { onDestroy(); });
    m_listeners.newPopup = m_layerSurface->m_events.newPopup.listen([this](const auto& resource) {
        if (popupHead())
            popupHead()->onNewPopup(makeWaylandPopupBackend(resource));
    });
}

CLayerSurface::~CLayerSurface() {
    if (m_wlSurface)
        m_wlSurface->unassign();

    // the monitorState() is destroyed before the renderer during compositor cleanup,
    // and render pass elements can keep this object alive until the renderer dies
    if (!State::monitorState())
        return;

    for (auto const& mon : State::monitorState()->allMonitors()) {
        for (auto& lsl : mon->m_layerSurfaceLayers) {
            std::erase_if(lsl, [this](auto& ls) { return ls.expired() || ls.get() == this; });
        }
    }
}

eViewType CLayerSurface::type() const {
    return VIEW_TYPE_LAYER_SURFACE;
}

bool CLayerSurface::mapped() const {
    return m_mapped && m_layerSurface && m_layerSurface->m_mapped && m_wlSurface && m_wlSurface->resource();
}

bool CLayerSurface::focusAvailable() const {
    return true;
}

std::optional<CBox> CLayerSurface::logicalBox() const {
    return surfaceLogicalBox();
}

std::optional<CBox> CLayerSurface::surfaceLogicalBox() const {
    if (!mapped() || !acceptsInput() || !alphaNonZero())
        return std::nullopt;

    return geometricBox(GEOMETRIC_CURRENT);
}

bool CLayerSurface::desktopComponent() const {
    return true;
}

void CLayerSurface::onDestroy() {
    LOG(Log::DEBUG, "LayerSurface {:x} destroyed", rc<uintptr_t>(m_layerSurface.get()));

    const auto SELF     = m_self.lock();
    const auto PMONITOR = m_monitor.lock();

    if (!PMONITOR)
        LOG(Log::WARN, "Layersurface destroyed on an invalid monitor (removed?)");

    if (m_mapped) {
        LOG(Log::DEBUG, "Forcing an unmap of a LS that did a straight destroy!");
        onUnmap();
    }

    resetPopupHead();
    resetSubsurfaceHead();

    m_flags |= LAYER_FLAG_DEAD;

    // rearrange to fix the reserved areas
    if (PMONITOR) {
        Desktop::View::arrangeLayersForMonitor(PMONITOR->m_id);
        PMONITOR->m_scheduledRecalc = true;

        // and damage
        if (m_ruleApplicator->dimAround().valueOrDefault())
            Monitor::Damage::monitor(PMONITOR);
        else
            Monitor::Damage::box(m_geometry);
    }

    m_layerSurface.reset();
    if (m_wlSurface)
        m_wlSurface->unassign();

    m_listeners.unmap.reset();
    m_listeners.destroy.reset();
    m_listeners.map.reset();
    m_listeners.commit.reset();
    m_listeners.newPopup.reset();

    Desktop::layerState()->removeSafe(SELF);
}

// Monitor only recognises a window as FS if it is FSMODE_FULLSCREEN so that's guaranteed here
bool CLayerSurface::isHiddenByFullscreen(const PHLMONITOR& monitor) const {
    return monitor && m_layer == ZWLR_LAYER_SHELL_V1_LAYER_TOP && !(m_flags & LAYER_FLAG_ABOVE_FULLSCREEN) &&
        Fullscreen::controller()->getPresentedFullscreenModes(monitor->getCurrentWorkspace()).internal == Fullscreen::FSMODE_FULLSCREEN;
}

void CLayerSurface::onMap() {
    LOG(Log::DEBUG, "LayerSurface {:x} mapped", rc<uintptr_t>(m_layerSurface.get()));

    m_mapped                = true;
    m_keyboardInteractivity = m_layerSurface->m_current.keyboardInteractivity;

    m_ruleApplicator->propertiesChanged(Desktop::Rule::RULE_PROP_ALL);

    m_layerSurface->m_surface->map();

    // fix if it changed its mon
    const auto PMONITOR = m_monitor.lock();

    if (!PMONITOR)
        return;

    static auto PALLOWNEWTOPOVERFULLSCREEN = CConfigValue<Config::BOOL>("layers:allow_new_top_layers_over_existing_fullscreen");

    // if PALLOWNEWTOPOVERFULLSCREEN = true: guard against making top layer elements, like bars, visible ontop of fullscreen
    // Monitor only recognises a window as FS if it is FSMODE_FULLSCREEN so that's guaranteed here
    if ((m_layer >= ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY) || (m_layer == ZWLR_LAYER_SHELL_V1_LAYER_TOP && (*PALLOWNEWTOPOVERFULLSCREEN)))
        m_flags |= LAYER_FLAG_ABOVE_FULLSCREEN;
    else
        m_flags &= ~LAYER_FLAG_ABOVE_FULLSCREEN;

    PMONITOR->m_scheduledRecalc = true;

    Desktop::View::arrangeLayersForMonitor(PMONITOR->m_id);

    m_wlSurface->resource()->enter(PMONITOR->m_self.lock());

    const bool KEYBOARD_EXCLUSIVE = m_layerSurface->m_current.keyboardInteractivity == ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE;

    if (KEYBOARD_EXCLUSIVE)
        Input::mgr()->addExclusiveKeyboardLayer(m_self);

    const bool GRABS_KEYBOARD = KEYBOARD_EXCLUSIVE ||
        (m_layerSurface->m_current.keyboardInteractivity != ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE &&
         // don't focus if constrained
         (Seat::mgr()->m_mouse.expired() || !Input::mgr()->isConstrained()));

    if (GRABS_KEYBOARD) {
        // TODO: use the new superb really very cool grab
        if (Seat::mgr()->m_seatGrab && !Seat::mgr()->m_seatGrab->accepts(m_wlSurface->resource()))
            Seat::mgr()->setGrab(nullptr);

        takeKeyboardFocus();
    }

    // update pointer focus
    Input::mgr()->refocusPointer();

    m_position = Vector2D(m_geometry.x, m_geometry.y);

    if (m_ruleApplicator->dimAround().valueOrDefault())
        Monitor::Damage::monitor(PMONITOR);
    else
        Monitor::Damage::box(m_geometry);

    m_realPosition->setConfig(Config::animationTree()->getAnimationPropertyConfig("layersIn"));
    m_realSize->setConfig(Config::animationTree()->getAnimationPropertyConfig("layersIn"));
    m_alpha.get(LS_ALPHA_FADE)->setConfig(Config::animationTree()->getAnimationPropertyConfig("fadeLayersIn"));

    // Only top layers should be hidden by a fullscreen window.
    if (!isHiddenByFullscreen(PMONITOR))
        m_animationController.apply(m_animationController.animateIn());

    IPC::Socket2::sock()->postEvent({.event = "openlayer", .data = m_namespace});
    Event::bus()->m_events.layer.opened.emit(m_self.lock());

    updateSurfaceScaleTransformDetails();
}

void CLayerSurface::onUnmap() {
    LOG(Log::DEBUG, "LayerSurface {:x} unmapped", rc<uintptr_t>(m_layerSurface.get()));

    IPC::Socket2::sock()->postEvent({.event = "closelayer", .data = m_layerSurface->m_layerNamespace});
    Event::bus()->m_events.layer.closed.emit(m_self.lock());

    Input::mgr()->removeExclusiveKeyboardLayer(m_self);

    if (!m_monitor) {
        LOG(Log::WARN, "Layersurface unmapping on invalid monitor (removed?) ignoring.");

        m_mapped = false;
        if (m_layerSurface && m_layerSurface->m_surface)
            m_layerSurface->m_surface->unmap();

        return;
    }

    // end any pending animations so that snapshot has right dimensions
    m_realPosition->warp();
    m_realSize->warp();

    // make a snapshot and start fade
    const auto SNAPSHOT    = !m_ruleApplicator->noanim().valueOrDefault() ? Render::renderer()->makeSnapshotFB(m_self.lock()) : nullptr;
    const auto SOURCEALPHA = m_alpha.getTotal();

    // FIXME: this shouldn't be needed but it is because style is decided by the fuckin anim from this
    m_realPosition->setConfig(Config::animationTree()->getAnimationPropertyConfig("layersOut"));
    m_realSize->setConfig(Config::animationTree()->getAnimationPropertyConfig("layersOut"));
    m_alpha.get(LS_ALPHA_FADE)->setConfig(Config::animationTree()->getAnimationPropertyConfig("fadeLayersOut"));

    Desktop::fadingOutState()->add(CLayerFadeout::create(m_self.lock(), SNAPSHOT, SOURCEALPHA));

    m_mapped = false;
    if (m_layerSurface && m_layerSurface->m_surface)
        m_layerSurface->m_surface->unmap();

    const auto PMONITOR = m_monitor.lock();

    const bool WASLASTFOCUS = Seat::mgr()->state().keyboardFocus == m_wlSurface->resource() || Seat::mgr()->state().pointerFocus == m_wlSurface->resource();

    if (!PMONITOR)
        return;

    // refocus if needed
    //                                vvvvvvvvvvvvv if there is a last focus and the last focus is not keyboard focusable, fallback to window
    if (WASLASTFOCUS ||
        (Desktop::focusState()->surface() && Desktop::focusState()->surface()->m_hlSurface && !Desktop::focusState()->surface()->m_hlSurface->keyboardFocusable())) {
        if (!Input::mgr()->refocusLastWindow(PMONITOR))
            Input::mgr()->refocus();
    } else if (Desktop::focusState()->surface() && Desktop::focusState()->surface() != m_wlSurface->resource())
        Seat::mgr()->setKeyboardFocus(Desktop::focusState()->surface());

    if (m_ruleApplicator->dimAround().valueOrDefault())
        Monitor::Damage::monitor(PMONITOR);
    else {
        Monitor::Damage::box(m_geometry);

        CBox surfGeom = {m_geometry.x, m_geometry.y, sc<int>(m_layerSurface->m_surface->m_current.size.x), sc<int>(m_layerSurface->m_surface->m_current.size.y)};
        Monitor::Damage::box(surfGeom);
    }

    Input::mgr()->simulateMouseMovement();

    Desktop::View::arrangeLayersForMonitor(PMONITOR->m_id);
}

void CLayerSurface::onCommit() {
    if (!m_layerSurface)
        return;

    if (!m_mapped) {
        // we're re-mapping if this is the case
        if (m_layerSurface->m_surface && !m_layerSurface->m_surface->m_current.texture) {
            m_geometry = {};
            Desktop::View::arrangeLayersForMonitor(monitorID());
        }

        return;
    }

    const auto PMONITOR = m_monitor.lock();

    if (!PMONITOR)
        return;

    if (m_layer == ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND || m_layer == ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM)
        PMONITOR->m_blurFBDirty = true;

    CBox           geomFixed       = {m_geometry.x, m_geometry.y, m_geometry.width, m_geometry.height};
    const uint32_t layoutCommitted = m_layerSurface->m_current.committed & ~CLayerShellResource::eCommittedState::STATE_KEYBOARD_INTERACTIVITY;
    if (layoutCommitted != 0) {
        if (m_layerSurface->m_current.committed & CLayerShellResource::eCommittedState::STATE_LAYER && m_layerSurface->m_current.layer != m_layer) {

            const auto NEW_LAYER = std::clamp(m_layerSurface->m_current.layer, ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY);

            for (auto it = PMONITOR->m_layerSurfaceLayers[m_layer].begin(); it != PMONITOR->m_layerSurfaceLayers[m_layer].end(); it++) {
                if (*it == m_self) {
                    PMONITOR->m_layerSurfaceLayers[NEW_LAYER].emplace_back(*it);
                    PMONITOR->m_layerSurfaceLayers[m_layer].erase(it);
                    break;
                }
            }

            m_layer = NEW_LAYER;

            if (m_ruleApplicator->dimAround().valueOrDefault())
                Monitor::Damage::monitor(PMONITOR);
            else {
                Monitor::Damage::box(geomFixed);
                damageLayerChildren(m_self.lock());
            }

            static auto PALLOWNEWTOPOVERFULLSCREEN = CConfigValue<Config::BOOL>("layers:allow_new_top_layers_over_existing_fullscreen");

            // if PALLOWNEWTOPOVERFULLSCREEN = true: guard against making top layer elements, like bars, visible ontop of fullscreen
            // Monitor only recognises a window as FS if it is FSMODE_FULLSCREEN so that's guaranteed here
            if ((m_layer >= ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY) || (m_layer == ZWLR_LAYER_SHELL_V1_LAYER_TOP && (*PALLOWNEWTOPOVERFULLSCREEN)))
                m_flags |= LAYER_FLAG_ABOVE_FULLSCREEN;
            else
                m_flags &= ~LAYER_FLAG_ABOVE_FULLSCREEN;

            // if in fullscreen, only top layers that are not allowed above it are hidden.
            *m_alpha.get(LS_ALPHA_FADE) = isHiddenByFullscreen(PMONITOR) ? 0.F : 1.F;

            if (m_layer == ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND || m_layer == ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM)
                PMONITOR->m_blurFBDirty = true; // so that blur is recalc'd

            if (Seat::mgr()->state().pointerFocus == m_wlSurface->resource())
                Input::mgr()->simulateMouseMovement();
        }

        Desktop::View::arrangeLayersForMonitor(PMONITOR->m_id);

        PMONITOR->m_scheduledRecalc = true;
    } else {
        // update geom if it changed
        if (m_layerSurface->m_surface->m_current.scale == 1 && PMONITOR->m_scale != 1.f && m_layerSurface->m_surface->m_current.viewport.hasDestination) {
            // fractional scaling. Dirty hack.
            m_geometry = {m_geometry.pos(), m_layerSurface->m_surface->m_current.viewport.destination};
        } else {
            // this is because some apps like e.g. rofi-lbonn can't fucking use the protocol correctly.
            m_geometry = {m_geometry.pos(), m_layerSurface->m_surface->m_current.size};
        }

        if (m_geometry != geomFixed) {
            Monitor::Damage::box(geomFixed);
            Monitor::Damage::box(m_geometry);
        }
    }

    m_position = Vector2D(m_geometry.x, m_geometry.y);

    if (m_realPosition->goal() != m_geometry.pos()) {
        if (m_realPosition->isBeingAnimated())
            *m_realPosition = m_geometry.pos();
        else
            m_realPosition->setValueAndWarp(m_geometry.pos());
    }
    if (m_realSize->goal() != m_geometry.size()) {
        if (m_realSize->isBeingAnimated())
            *m_realSize = m_geometry.size();
        else
            m_realSize->setValueAndWarp(m_geometry.size());
    }

    if (m_mapped && (m_layerSurface->m_current.committed & CLayerShellResource::eCommittedState::STATE_KEYBOARD_INTERACTIVITY)) {
        bool WASLASTFOCUS = false;
        m_layerSurface->m_surface->breadthfirst(
            [&WASLASTFOCUS](SP<CWLSurfaceResource> surf, const Vector2D& offset, void* data) { WASLASTFOCUS = WASLASTFOCUS || Seat::mgr()->state().keyboardFocus == surf; },
            nullptr);
        if (!WASLASTFOCUS && popupHead()) {
            popupHead()->breadthfirst(
                [&WASLASTFOCUS](WP<Desktop::View::CPopup> popup, void* data) {
                    WASLASTFOCUS = WASLASTFOCUS || (popup->wlSurface() && Seat::mgr()->state().keyboardFocus == popup->wlSurface()->resource());
                },
                nullptr);
        }
        const bool WAS_KEYBOARD_EXCLUSIVE = m_keyboardInteractivity == ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE;
        const bool KEYBOARD_EXCLUSIVE     = m_layerSurface->m_current.keyboardInteractivity == ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE;

        if (!WAS_KEYBOARD_EXCLUSIVE && KEYBOARD_EXCLUSIVE)
            Input::mgr()->addExclusiveKeyboardLayer(m_self);
        else if (WAS_KEYBOARD_EXCLUSIVE && !KEYBOARD_EXCLUSIVE)
            Input::mgr()->removeExclusiveKeyboardLayer(m_self);

        // if the surface was focused and interactive but now isn't, refocus
        if (WASLASTFOCUS && m_layerSurface->m_current.keyboardInteractivity == ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE) {
            // moveMouseUnified won't focus non interactive layers but it won't unfocus them either,
            // so unfocus the surface here.
            Desktop::focusState()->rawSurfaceFocus(nullptr);
            Input::mgr()->refocusLastWindow(m_monitor.lock());
        } else if (WASLASTFOCUS && WAS_KEYBOARD_EXCLUSIVE && m_layerSurface->m_current.keyboardInteractivity == ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND) {
            Input::mgr()->simulateMouseMovement();
        } else if (!WAS_KEYBOARD_EXCLUSIVE && KEYBOARD_EXCLUSIVE) {
            // if now exclusive and not previously
            Seat::mgr()->setGrab(nullptr);
            takeKeyboardFocus();
            Input::mgr()->simulateMouseMovement();
        }
    }

    m_keyboardInteractivity = m_layerSurface->m_current.keyboardInteractivity;

    Monitor::Damage::surface(m_wlSurface->resource(), m_position.x, m_position.y);

    updateSurfaceScaleTransformDetails();
}

void CLayerSurface::takeKeyboardFocus() {
    Input::mgr()->releaseAllMouseButtons();
    Desktop::focusState()->rawSurfaceFocus(m_wlSurface->resource());

    // Release the old pointer focus so native constraints and confine_pointer rules cannot
    // prevent the subsequent mouse movement from hit-testing the layer.
    if (Seat::mgr()->state().keyboardFocus == m_wlSurface->resource() && Seat::mgr()->state().pointerFocus != m_wlSurface->resource())
        Seat::mgr()->setPointerFocus(nullptr, {});
}

MONITORID CLayerSurface::monitorID() {
    return m_monitor ? m_monitor->m_id : MONITOR_INVALID;
}

pid_t CLayerSurface::getPID() {
    pid_t PID = -1;

    if (!m_layerSurface || !m_layerSurface->m_surface || !m_layerSurface->m_surface->getResource() || !m_layerSurface->m_surface->getResource()->resource() ||
        !m_layerSurface->m_surface->getResource()->client())
        return -1;

    wl_client_get_credentials(m_layerSurface->m_surface->getResource()->client(), &PID, nullptr, nullptr);

    return PID;
}

void CLayerSurface::updateSurfaceScaleTransformDetails() {
    if (!mapped())
        return;

    const auto PMONITOR = m_monitor.lock();

    if (!PMONITOR)
        return;

    auto surf = m_layerSurface->m_surface.lock();

    if (!surf)
        return;

    surf->breadthfirst(
        [PMONITOR](SP<CWLSurfaceResource> s, const Vector2D& offset, void* d) {
            const auto PSURFACE = CWLSurface::fromResource(s);

            if (!PSURFACE)
                return;

            PSURFACE->sendScale(PMONITOR->m_scale);
            PSURFACE->sendTransform(PMONITOR->m_transform);
        },
        nullptr);
}

Types::CMultiAVarContainer<float, uint8_t>& CLayerSurface::alpha() {
    return m_alpha;
}

const Types::CMultiAVarContainer<float, uint8_t>& CLayerSurface::alpha() const {
    return m_alpha;
}

std::optional<uint8_t> CLayerSurface::alphaGenericToKey(eAlphaModifiableProp p) {
    switch (p) {
        case IAlphaModifiable::ALPHA_MODIFIABLE_FADE: return LS_ALPHA_FADE;

        // this is here to suppress the warning
        case IAlphaModifiable::ALPHA_MODIFIABLE_LAST: return std::nullopt;
    }

    static_assert(ALPHA_MODIFIABLE_LAST == 1);
    UNREACHABLE();
}

bool CLayerSurface::shouldBlur() const {
    static auto PBLUR = CConfigValue<Config::BOOL>("decoration:blur:enabled");
    if (!*PBLUR)
        return false;

    auto surface = wlSurface();
    if (surface && surface->m_hasBackgroundEffect)
        return !surface->m_blurRegion.empty();

    return m_ruleApplicator->blur().valueOrDefault();
}

bool CLayerSurface::cantLockCursor() const {
    return false;
}
