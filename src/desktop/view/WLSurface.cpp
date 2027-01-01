#include "WLSurface.hpp"
#include "../../output/SurfaceDamage.hpp"
#include "LayerSurface.hpp"
#include "window/Window.hpp"
#include "../../protocols/platform/core/Compositor.hpp"
#include "../../protocols/platform/shell/LayerShell.hpp"
#include "../../protocols/platform/surface/FractionalScale.hpp"
#include "../../pointer/cursor/CursorVisibilityController.hpp"
#include "../../protocols/platform/core/Output.hpp"
#include "../../state/MonitorState.hpp"
#include "window/WindowMetadata.hpp"
#include "window/WindowBackend.hpp"
#include "window/WindowPresentation.hpp"
#include "types/AlphaModifiable.hpp"

#include <cmath>

using namespace Desktop;
using namespace Desktop::View;

void CWLSurface::assign(SP<CWLSurfaceResource> pSurface) {
    m_resource = pSurface;
    init();
    m_inert = false;
}

void CWLSurface::assign(SP<CWLSurfaceResource> pSurface, SP<IView> pOwner) {
    m_view     = pOwner;
    m_resource = pSurface;
    init();
    m_inert = false;
}

void CWLSurface::unassign() {
    destroy();
}

CWLSurface::~CWLSurface() {
    destroy();
}

bool CWLSurface::exists() const {
    return !!m_resource;
}

SP<CWLSurfaceResource> CWLSurface::resource() const {
    return m_resource.lock();
}

bool CWLSurface::small() const {
    if (!m_view || m_view->type() != VIEW_TYPE_WINDOW || !exists())
        return false;

    if (!m_resource->m_current.texture)
        return false;

    const auto O = dynamicPointerCast<CWindow>(m_view.lock());
    if (!O || !O->mapped() || !O->acceptsInput() || !O->alphaNonZero())
        return false;

    const auto REPORTED_SIZE = O->backend().reportedSize();

    return REPORTED_SIZE.x > m_resource->m_current.size.x + 1 || REPORTED_SIZE.y > m_resource->m_current.size.y + 1;
}

Vector2D CWLSurface::correctSmallVec() const {
    if (!m_view || m_view->type() != VIEW_TYPE_WINDOW || !exists() || !small() || m_fillIgnoreSmall)
        return {};

    const auto SIZE = m_resource->m_current.size;
    const auto O    = dynamicPointerCast<CWindow>(m_view.lock());
    const auto REP  = O->backend().reportedSize();

    return Vector2D{(REP.x - SIZE.x) / 2, (REP.y - SIZE.y) / 2}.clamp({}, {INFINITY, INFINITY}) * (O->size(Desktop::View::IGeometric::GEOMETRIC_CURRENT) / REP);
}

CRegion CWLSurface::computeDamage(const std::optional<CBox>& box) const {
    if (!m_resource->m_current.texture)
        return {};

    const auto BUFSIZE = m_resource->m_current.bufferSize;
    if (BUFSIZE.x <= 0 || BUFSIZE.y <= 0)
        return {};

    const auto SCALEDSRCSIZE =
        m_resource->m_current.viewport.hasSource ? m_resource->m_current.viewport.source.size() * m_resource->m_current.scale : m_resource->m_current.bufferSize;
    if (SCALEDSRCSIZE.x <= 0 || SCALEDSRCSIZE.y <= 0)
        return {};

    const auto SURFSIZE = m_resource->m_current.size;
    if (SURFSIZE.x <= 0 || SURFSIZE.y <= 0)
        return {};

    std::optional<Vector2D> boxSize;
    if (box.has_value()) {
        boxSize = box->size();

        if (m_view->type() == VIEW_TYPE_WINDOW) {
            const auto WINDOW = dynamicPointerCast<CWindow>(m_view.lock());
            if (!WINDOW)
                return {};

            boxSize = WINDOW->backend().surfaceLocalToBuffer(boxSize.value());
        }

        if (boxSize->x <= 0 || boxSize->y <= 0)
            return {};
    }

    CRegion damage = m_resource->m_current.accumulateBufferDamage();
    damage.transform(Math::wlTransformToHyprutils(m_resource->m_current.transform), BUFSIZE.x, BUFSIZE.y);

    if (m_resource->m_current.viewport.hasSource) {
        const auto SOURCE = m_resource->m_current.viewport.source.copy().scale(m_resource->m_current.scale);
        damage.intersect(SOURCE).translate(-SOURCE.pos());
    }

    // Convert buffer damage to logical coordinates
    damage.scale(SURFSIZE / SCALEDSRCSIZE);

    // Center damage within the reported window size
    if (m_view && m_view->type() == VIEW_TYPE_WINDOW && small() && !m_fillIgnoreSmall) {
        const auto WINDOW = dynamicPointerCast<CWindow>(m_view.lock());
        if (WINDOW) {
            const auto REP = WINDOW->backend().reportedSize();
            damage.translate(((REP - SURFSIZE) / 2.0).clamp({}, {INFINITY, INFINITY}));
        }
    }

    if (boxSize)
        Monitor::clipSurfaceDamage(damage, *boxSize);

    return damage;
}

void CWLSurface::destroy() {
    if (!m_resource)
        return;

    m_events.destroy.emit();

    m_listeners.destroy.reset();
    m_resource->m_hlSurface.reset();
    m_resource->m_host.reset();
    m_view.reset();
    m_inert = true;

    if (Pointer::Cursor::visibility())
        Pointer::Cursor::visibility()->forgetSurface(this);

    m_resource.reset();

    LOG(Log::DEBUG, "CWLSurface {:x} called destroy()", rc<uintptr_t>(this));
}

void CWLSurface::init() {
    if (!m_resource)
        return;

    RASSERT(!m_resource->m_hlSurface, "Attempted to duplicate CWLSurface ownership!");

    m_resource->m_hlSurface = m_self.lock();
    m_resource->m_host      = WP<ISurfaceHost>(m_self.lock());

    m_listeners.destroy = m_resource->m_events.destroy.listen([this] { destroy(); });

    LOG(Log::DEBUG, "CWLSurface {:x} called init()", rc<uintptr_t>(this));
}

SP<IView> CWLSurface::view() const {
    return m_view.lock();
}

bool CWLSurface::desktopComponent() const {
    return !!m_view;
}

std::optional<CBox> CWLSurface::getSurfaceBoxGlobal() const {
    if (!desktopComponent())
        return {};

    return m_view->surfaceLogicalBox();
}

SP<Desktop::View::CWLSurface> CWLSurface::fromResource(SP<CWLSurfaceResource> pSurface) {
    if (!pSurface)
        return nullptr;
    return pSurface->m_hlSurface.lock();
}

bool CWLSurface::keyboardFocusable() const {
    if (!m_view)
        return false;
    if (m_view->type() == VIEW_TYPE_WINDOW || m_view->type() == VIEW_TYPE_SUBSURFACE || m_view->type() == VIEW_TYPE_POPUP)
        return true;
    if (const auto LS = CLayerSurface::fromView(m_view.lock()); LS && LS->m_layerSurface)
        return LS->m_layerSurface->m_current.keyboardInteractivity != ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE;
    return false;
}

void CWLSurface::sendScale(float scale) const {
    // FIXME: huge band-aid for weird ass shit ass behavior where onUnmap can call with m_resource alive but underlying null
    if (m_resource.expired() || !m_resource->good())
        return;

    m_resource->sendPreferredScale(sc<uint32_t>(std::ceil(scale)));
    PROTO::fractional->sendScale(m_resource.lock(), scale);
}

void CWLSurface::sendTransform(wl_output_transform xform) const {
    if (m_resource.expired() || !m_resource->good())
        return;

    m_resource->sendPreferredTransform(xform);
}

void CWLSurface::activate(bool activate) const {
    const auto PWINDOW = CWindow::fromView(view());
    if (!PWINDOW) {
        LOG(Log::TRACE, "CWLSurface::activate on non-window surface, ignoring");
        return;
    }

    if (activate) {
        PWINDOW->backend().setMinimized(false);
        PWINDOW->backend().restackToTop();
    }

    PWINDOW->backend().setActive(activate);
}

std::optional<SSurfaceHostVisibility> CWLSurface::visibility() const {
    const auto VIEW = view();
    if (!VIEW)
        return std::nullopt;

    const auto& window        = VIEW->type() == VIEW_TYPE_WINDOW ? dynamicPointerCast<CWindow>(VIEW) : nullptr;
    const auto  alphaModifier = dynamicPointerCast<IAlphaModifiable>(VIEW);

    return SSurfaceHostVisibility{
        .shown = VIEW->mapped() && VIEW->acceptsInput() && (!alphaModifier || alphaModifier->alphaNonZero()) && //
            (!window || std::ranges::any_of(State::monitorState()->monitors(), [window](const auto& mon) { return window->presentation().visibleOn(mon); })),
        .rendersUnfocused = window && window->m_ruleApplicator->renderUnfocused().valueOr(false),
    };
}

std::string CWLSurface::windowAppID() const {
    const auto WINDOW = CWindow::fromView(view());
    return WINDOW ? WINDOW->metadata().appID() : "";
}

SP<CWLOutputProtocol> CWLSurface::windowOutput() const {
    const auto WINDOW = CWindow::fromView(view());
    return WINDOW ? CWLOutputProtocol::forMonitor(WINDOW->m_monitor.lock()) : nullptr;
}

Vector2D CWLSurface::bufferToSurfaceLocal(const Vector2D& buffer) const {
    const auto WINDOW = CWindow::fromView(view());
    return WINDOW ? WINDOW->backend().bufferToSurfaceLocal(buffer) : buffer;
}
