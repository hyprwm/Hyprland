#include "Subsurface.hpp"
#include "../../render/SurfaceGeometry.hpp"
#include "../state/FocusState.hpp"
#include "window/Window.hpp"
#include "../../config/ConfigValue.hpp"
#include "../../protocols/platform/core/Compositor.hpp"
#include "../../protocols/platform/core/Subcompositor.hpp"
#include "../../input/InputManager.hpp"
#include "../../output/Monitor.hpp"
#include "../../output/MonitorScanoutController.hpp"
#include "window/WindowPresentation.hpp"
#include "../../output/Damage.hpp"
#include "LayerSurface.hpp"

using namespace Desktop;
using namespace Desktop::View;

SP<CSubsurface> CSubsurface::create(PHLWINDOW pOwner) {
    auto subsurface            = SP<CSubsurface>(new CSubsurface());
    subsurface->m_windowParent = pOwner;
    subsurface->m_self         = subsurface;

    subsurface->initSignals();
    subsurface->initExistingSubsurfaces(pOwner->wlSurface()->resource());
    subsurface->initView(subsurface, VIEW_TYPE_SUBSURFACE);
    return subsurface;
}

SP<CSubsurface> CSubsurface::create(WP<Desktop::View::CPopup> pOwner) {
    auto subsurface           = SP<CSubsurface>(new CSubsurface());
    subsurface->m_popupParent = pOwner;
    subsurface->m_self        = subsurface;
    subsurface->initSignals();
    subsurface->initExistingSubsurfaces(pOwner->wlSurface()->resource());
    subsurface->initView(subsurface, VIEW_TYPE_SUBSURFACE);
    return subsurface;
}

SP<CSubsurface> CSubsurface::create(PHLLS pOwner) {
    auto subsurface                  = SP<CSubsurface>(new CSubsurface());
    subsurface->m_layerSurfaceParent = pOwner;
    subsurface->m_self               = subsurface;
    subsurface->initSignals();
    subsurface->initExistingSubsurfaces(pOwner->wlSurface()->resource());
    subsurface->initView(subsurface, VIEW_TYPE_SUBSURFACE);
    return subsurface;
}

SP<CSubsurface> CSubsurface::create(SP<CWLSubsurfaceResource> pSubsurface, PHLWINDOW pOwner) {
    auto subsurface            = SP<CSubsurface>(new CSubsurface());
    subsurface->m_windowParent = pOwner;
    subsurface->m_subsurface   = pSubsurface;
    subsurface->m_self         = subsurface;
    subsurface->wlSurface()    = CWLSurface::create();
    subsurface->wlSurface()->assign(pSubsurface->m_surface.lock(), subsurface);
    subsurface->initSignals();
    subsurface->initExistingSubsurfaces(pSubsurface->m_surface.lock());
    subsurface->initView(subsurface, VIEW_TYPE_SUBSURFACE);
    subsurface->syncScaleTransform();
    return subsurface;
}

SP<CSubsurface> CSubsurface::create(SP<CWLSubsurfaceResource> pSubsurface, WP<Desktop::View::CPopup> pOwner) {
    auto subsurface           = SP<CSubsurface>(new CSubsurface());
    subsurface->m_popupParent = pOwner;
    subsurface->m_subsurface  = pSubsurface;
    subsurface->m_self        = subsurface;
    subsurface->wlSurface()   = CWLSurface::create();
    subsurface->wlSurface()->assign(pSubsurface->m_surface.lock(), subsurface);
    subsurface->initSignals();
    subsurface->initExistingSubsurfaces(pSubsurface->m_surface.lock());
    subsurface->initView(subsurface, VIEW_TYPE_SUBSURFACE);
    subsurface->syncScaleTransform();
    return subsurface;
}

SP<CSubsurface> CSubsurface::create(SP<CWLSubsurfaceResource> pSubsurface, PHLLS pOwner) {
    auto subsurface                  = SP<CSubsurface>(new CSubsurface());
    subsurface->m_layerSurfaceParent = pOwner;
    subsurface->m_subsurface         = pSubsurface;
    subsurface->m_self               = subsurface;
    subsurface->wlSurface()          = CWLSurface::create();
    subsurface->wlSurface()->assign(pSubsurface->m_surface.lock(), subsurface);
    subsurface->initSignals();
    subsurface->initExistingSubsurfaces(pSubsurface->m_surface.lock());
    subsurface->initView(subsurface, VIEW_TYPE_SUBSURFACE);
    subsurface->syncScaleTransform();
    return subsurface;
}

SP<CSubsurface> CSubsurface::fromView(SP<IView> v) {
    if (!v || v->type() != VIEW_TYPE_SUBSURFACE)
        return nullptr;
    return dynamicPointerCast<CSubsurface>(v);
}

CSubsurface::CSubsurface() : IView(CWLSurface::create()) {
    ;
}

eViewType CSubsurface::type() const {
    return VIEW_TYPE_SUBSURFACE;
}

bool CSubsurface::mapped() const {
    return m_wlSurface && m_wlSurface->resource() && m_wlSurface->resource()->m_mapped;
}

bool CSubsurface::focusAvailable() const {
    if (!m_windowParent.expired()) {
        const auto WINDOW = m_windowParent.lock();
        return WINDOW->mapped() && WINDOW->acceptsInput() && WINDOW->presentation().visible();
    }
    if (m_popupParent)
        return m_popupParent->mapped() && m_popupParent->acceptsInput();
    if (!m_layerSurfaceParent.expired())
        return m_layerSurfaceParent->focusAvailable();
    if (m_parent)
        return m_parent->mapped() && m_parent->acceptsInput();

    return false;
}

bool CSubsurface::desktopComponent() const {
    return true;
}

std::optional<CBox> CSubsurface::logicalBox() const {
    return surfaceLogicalBox();
}

std::optional<CBox> CSubsurface::surfaceLogicalBox() const {
    if (!mapped() || !acceptsInput())
        return std::nullopt;

    return geometricBox(GEOMETRIC_CURRENT);
}

Vector2D CSubsurface::position(eGeometricValueType) const {
    return coordsGlobal();
}

Vector2D CSubsurface::size(eGeometricValueType) const {
    if (m_wlSurface && m_wlSurface->resource())
        return m_wlSurface->resource()->m_current.size;

    return m_lastSize;
}

CBox CSubsurface::geometricBox(eGeometricValueType t) const {
    return {position(t), size(t)};
}

void CSubsurface::initSignals() {
    if (m_subsurface) {
        m_listeners.commitSubsurface  = m_subsurface->m_surface->m_events.commit.listen([this] { onCommit(); });
        m_listeners.destroySubsurface = m_subsurface->m_events.destroy.listen([this] { onDestroy(); });
        m_listeners.mapSubsurface     = m_subsurface->m_surface->m_events.map.listen([this] { onMap(); });
        m_listeners.unmapSubsurface   = m_subsurface->m_surface->m_events.unmap.listen([this] { onUnmap(); });
        m_listeners.newSubsurface     = m_subsurface->m_surface->m_events.newSubsurface.listen([this](const auto& resource) { onNewSubsurface(resource); });
    } else {
        if (m_windowParent)
            m_listeners.newSubsurface = m_windowParent->wlSurface()->resource()->m_events.newSubsurface.listen([this](const auto& resource) { onNewSubsurface(resource); });
        else if (m_popupParent)
            m_listeners.newSubsurface = m_popupParent->wlSurface()->resource()->m_events.newSubsurface.listen([this](const auto& resource) { onNewSubsurface(resource); });
        else if (!m_layerSurfaceParent.expired())
            m_listeners.newSubsurface = m_layerSurfaceParent->wlSurface()->resource()->m_events.newSubsurface.listen([this](const auto& resource) { onNewSubsurface(resource); });
        else
            ASSERT(false);
    }
}

void CSubsurface::checkSiblingDamage() {
    if (!m_parent)
        return; // ??????????

    const auto   WINDOW = m_windowParent.lock();
    const double SCALE  = WINDOW && WINDOW->backend().isX11() ? 1.0 / WINDOW->backend().surfaceScale() : 1.0;

    for (auto const& n : m_parent->m_children) {
        if (n.get() == this)
            continue;

        const auto COORDS = n->coordsGlobal();
        Monitor::Damage::surface(n->wlSurface()->resource(), COORDS.x, COORDS.y, SCALE);
    }
}

void CSubsurface::recheckDamageForSubsurfaces(int depth) {
    if (depth > 32)
        return;

    for (auto const& n : m_children) {
        const auto COORDS = n->coordsGlobal();
        const auto SIZE   = n->size();

        const bool GEOMETRYUNCHANGED = n->m_hasLastRecheckGeometry && COORDS.x == n->m_lastRecheckGlobalPos.x && COORDS.y == n->m_lastRecheckGlobalPos.y &&
            SIZE.x == n->m_lastRecheckGlobalSize.x && SIZE.y == n->m_lastRecheckGlobalSize.y;

        if (!GEOMETRYUNCHANGED) {
            // damage the old area to clear stale pixels
            if (n->m_hasLastRecheckGeometry)
                Monitor::Damage::box(CBox{n->m_lastRecheckGlobalPos, n->m_lastRecheckGlobalSize}.expand(4));

            n->m_lastRecheckGlobalPos   = COORDS;
            n->m_lastRecheckGlobalSize  = SIZE;
            n->m_hasLastRecheckGeometry = true;

            // damage the new area
            Monitor::Damage::box(CBox{COORDS, SIZE}.expand(4));
        }

        // recurse into children to handle nested subsurface trees
        n->recheckDamageForSubsurfaces(depth + 1);
    }
}

void CSubsurface::onCommit() {
    // no damaging if it's not visible
    if (!m_windowParent.expired() && (!m_windowParent->mapped() || !m_windowParent->m_workspace->visible())) {
        m_lastSize = m_wlSurface->resource()->m_current.size;

        static auto PLOGDAMAGE = CConfigValue<Config::BOOL>("debug:log_damage");
        if (*PLOGDAMAGE)
            LOG(Log::DEBUG, "Refusing to commit damage from a subsurface of {} because it's invisible.", m_windowParent.lock());
        return;
    }

    const auto COORDS = coordsGlobal();

    // damageSurface consumes damage, so snapshot it for the tearing check below
    const bool HADDAMAGE = !m_wlSurface->resource()->m_current.damage.empty() || !m_wlSurface->resource()->m_current.bufferDamage.empty();

    Monitor::Damage::surface(m_wlSurface->resource(), COORDS.x, COORDS.y);

    if (m_popupParent && !m_popupParent->inert() && m_popupParent->wlSurface())
        m_popupParent->recheckTree();
    if (!m_windowParent.expired()) // I hate you firefox why are you doing this
        m_windowParent->popupHead()->recheckTree();

    // I do not think this is correct, but it solves a lot of issues with some apps (e.g. firefox)
    checkSiblingDamage();

    if (m_lastSize != m_wlSurface->resource()->m_current.size || m_lastPosition != m_subsurface->m_position) {
        damageLastArea();
        m_lastSize     = m_wlSurface->resource()->m_current.size;
        m_lastPosition = m_subsurface->m_position;
    }

    // tearing: if we are the solitary resource (e.g. wine wayland), our commits drive torn repaints
    if (const auto PWINDOW = m_windowParent.lock(); PWINDOW && PWINDOW->m_monitor && PWINDOW->getSolitaryResource() == m_wlSurface->resource())
        PWINDOW->m_monitor->scanout().onSurfaceCommit(PWINDOW, m_wlSurface->resource(), HADDAMAGE);
}

void CSubsurface::onDestroy() {
    // destroy children
    m_children.clear();

    m_inert = true;

    if (!m_subsurface)
        return; // dummy node, nothing to do, it's the parent dying

    // kill ourselves
    std::erase_if(m_parent->m_children, [this](const auto& other) { return other.get() == this; });
}

void CSubsurface::onNewSubsurface(SP<CWLSubsurfaceResource> pSubsurface) {
    WP<CSubsurface> PSUBSURFACE;

    if (!m_windowParent.expired())
        PSUBSURFACE = m_children.emplace_back(CSubsurface::create(pSubsurface, m_windowParent.lock()));
    else if (m_popupParent)
        PSUBSURFACE = m_children.emplace_back(CSubsurface::create(pSubsurface, m_popupParent));
    else if (!m_layerSurfaceParent.expired())
        PSUBSURFACE = m_children.emplace_back(CSubsurface::create(pSubsurface, m_layerSurfaceParent.lock()));

    PSUBSURFACE->m_self = PSUBSURFACE;

    ASSERT(PSUBSURFACE);

    PSUBSURFACE->m_parent = m_self;
}

void CSubsurface::onMap() {
    m_lastSize               = m_wlSurface->resource()->m_current.size;
    m_lastPosition           = m_subsurface->m_position;
    m_hasLastRecheckGeometry = false;

    const auto COORDS = coordsGlobal();
    CBox       box{COORDS, m_lastSize};
    box.expand(4);
    Monitor::Damage::box(box);

    if (!m_windowParent.expired())
        m_windowParent->updateSurfaceScaleTransformDetails();
    else if (!m_layerSurfaceParent.expired())
        m_layerSurfaceParent->updateSurfaceScaleTransformDetails();
}

void CSubsurface::onUnmap() {
    damageLastArea();

    m_hasLastRecheckGeometry = false;

    if (m_wlSurface->resource() == Desktop::focusState()->surface())
        Input::mgr()->releaseAllMouseButtons();

    Input::mgr()->simulateMouseMovement();

    // TODO: should this remove children? Currently it won't, only on .destroy
}

void CSubsurface::damageLastArea() {
    const auto     COORDS = coordsGlobal() + m_lastPosition - m_subsurface->m_position;

    const Vector2D MAX_DAMAGE_SIZE = m_wlSurface && m_wlSurface->resource() ?
        Vector2D{
            std::max(m_lastSize.x, m_wlSurface->resource()->m_current.size.x),
            std::max(m_lastSize.y, m_wlSurface->resource()->m_current.size.y),
        } :
        m_lastSize;

    CBox           box{COORDS, m_lastSize};
    box.expand(4);
    Monitor::Damage::box(box);
}

Vector2D CSubsurface::coordsRelativeToParent() const {
    if (!m_subsurface)
        return {};
    return m_subsurface->posRelativeToParent();
}

Vector2D CSubsurface::coordsGlobal() const {
    Vector2D coords = coordsRelativeToParent();

    if (!m_windowParent.expired())
        coords += m_windowParent->position(Desktop::View::IGeometric::GEOMETRIC_CURRENT);
    else if (m_popupParent)
        coords += m_popupParent->coordsGlobal();
    else if (!m_layerSurfaceParent.expired())
        coords += m_layerSurfaceParent->position(Desktop::View::IGeometric::GEOMETRIC_CURRENT);

    return coords;
}

Vector2D CSubsurface::renderScale() const {
    return Render::windowSubsurfaceScale(m_windowParent.lock());
}

PHLWINDOW CSubsurface::windowParent() const {
    return m_windowParent.lock();
}

PHLLS CSubsurface::layerSurfaceParent() const {
    return m_layerSurfaceParent.lock();
}

SP<CPopup> CSubsurface::popupParent() const {
    return m_popupParent.lock();
}

void CSubsurface::initExistingSubsurfaces(SP<CWLSurfaceResource> pSurface) {
    for (auto const& s : pSurface->m_subsurfaces) {
        if (!s || s->m_surface->m_hlSurface /* already assigned */)
            continue;
        onNewSubsurface(s.lock());
    }
}

void CSubsurface::syncScaleTransform() const {
    PHLMONITOR pMonitor;

    if (!m_windowParent.expired())
        pMonitor = m_windowParent->m_monitor.lock();
    else if (m_popupParent)
        pMonitor = m_popupParent->getMonitor();
    else if (!m_layerSurfaceParent.expired())
        pMonitor = m_layerSurfaceParent->m_monitor.lock();

    if (!pMonitor)
        return;

    m_wlSurface->sendScale(pMonitor->m_scale);
    m_wlSurface->sendTransform(pMonitor->m_transform);
}

Vector2D CSubsurface::size() {
    return m_wlSurface->resource()->m_current.size;
}

size_t CSubsurface::allChildrenCount() const {
    return countChildren(false);
}

size_t CSubsurface::allMappedChildrenCount() const {
    return countChildren(true);
}

size_t CSubsurface::countChildren(bool onlyMapped) const {
    size_t                       count = 0;
    std::vector<SP<CSubsurface>> subsurfaces;
    subsurfaces.emplace_back(m_self.lock());

    for (size_t i = 0; i < subsurfaces.size(); ++i) {
        const auto& subsurface = subsurfaces[i];
        if (!subsurface)
            continue;

        for (const auto& c : subsurface->m_children) {
            if (!c)
                continue;

            subsurfaces.emplace_back(c);
            if (!onlyMapped || c->mapped())
                count++;
        }
    }

    return count;
}

bool CSubsurface::cantLockCursor() const {
    if (!m_windowParent.expired())
        return m_windowParent->cantLockCursor();
    if (m_popupParent)
        return m_popupParent->cantLockCursor();
    if (!m_layerSurfaceParent.expired())
        return m_layerSurfaceParent->cantLockCursor();
    if (m_parent)
        return m_parent->cantLockCursor();

    return false;
}
