#include "CHyprBorderDecoration.hpp"
#include "BorderGeometry.hpp"

#include "../../desktop/view/window/WindowGroupMembership.hpp"
#include "../../desktop/view/window/WindowPresentation.hpp"
#include "../../desktop/view/window/Window.hpp"
#include "../../desktop/state/WindowState.hpp"
#include "../../desktop/view/Group.hpp"
#include "../../config/ConfigValue.hpp"
#include "../../desktop/state/FocusState.hpp"
#include "../../layout/target/Target.hpp"
#include "../../fullscreen/FullscreenController.hpp"
#include "../pass/BorderPassElement.hpp"
#include "../Renderer.hpp"
#include "../WindowRenderPresentation.hpp"
#include "../../state/MonitorState.hpp"

#include <hyprutils/utils/ScopeGuard.hpp>

CHyprBorderDecoration::CHyprBorderDecoration(PHLWINDOW pWindow) :
    IHyprWindowDecoration(pWindow), m_window(pWindow), m_gradient(Config::CGradientValueData{CHyprColor(sc<uint64_t>(0))}) {
    ;
}

SDecorationPositioningInfo CHyprBorderDecoration::getPositioningInfo() {
    const auto BORDERSIZE = borderExtent();
    m_extents             = {{BORDERSIZE, BORDERSIZE}, {BORDERSIZE, BORDERSIZE}};

    SDecorationPositioningInfo info;
    info.priority       = DECORATION_PRIORITY_BORDER;
    info.policy         = DECORATION_POSITION_STICKY;
    info.desiredExtents = m_extents;
    info.reserved       = true;
    info.edges          = DECORATION_EDGE_BOTTOM | DECORATION_EDGE_LEFT | DECORATION_EDGE_RIGHT | DECORATION_EDGE_TOP;

    m_reportedExtents = m_extents;
    return info;
}

void CHyprBorderDecoration::onPositioningReply(const SDecorationPositioningReply& reply) {
    m_assignedGeometry = reply.assignedGeometry;
}

CBox CHyprBorderDecoration::assignedBoxGlobal() {
    const auto PRESENTATION = m_window->presentation().renderPresentation();
    return assignedBoxGlobal(PRESENTATION).translate(PRESENTATION.floatingOffset);
}

CBox CHyprBorderDecoration::assignedBoxGlobal(const Render::SWindowRenderPresentation& presentation) {
    CBox box = m_assignedGeometry;
    box.translate(Render::decorationPositioner()->getEdgeDefinedPoint(DECORATION_EDGE_BOTTOM | DECORATION_EDGE_LEFT | DECORATION_EDGE_RIGHT | DECORATION_EDGE_TOP, m_window));

    return box.translate(presentation.workspaceOffset);
}

void CHyprBorderDecoration::draw(Render::CRenderContext& ctx, PHLMONITOR pMonitor, float const& a, const Render::SWindowRenderPresentation& presentation) {
    const auto borderSize = renderBorderSize();
    if (borderSize == 0)
        return;

    if (m_assignedGeometry.width < m_extents.topLeft.x + 1 || m_assignedGeometry.height < m_extents.topLeft.y + 1)
        return;

    // Shrink while still window-relative, so the fractional extent cancels out exactly before rounding.
    const auto ORIGIN = Render::decorationPositioner()->getEdgeDefinedPoint(DECORATION_EDGE_BOTTOM | DECORATION_EDGE_LEFT | DECORATION_EDGE_RIGHT | DECORATION_EDGE_TOP, m_window) +
        presentation.workspaceOffset + presentation.floatingOffset - pMonitor->m_position;
    CBox windowBox = m_assignedGeometry.copy().expand(-m_extents.topLeft.x).translate(ORIGIN).scale(pMonitor->m_scale).round();

    if (windowBox.width < 1 || windowBox.height < 1)
        return;

    const auto                      GRADIENT         = m_gradient.renderState();
    const auto                      ROUNDINGBASE     = Math::SCornerRadii{m_window->presentation().rounding()};
    const auto                      ROUNDING         = ROUNDINGBASE * pMonitor->m_scale;
    const auto                      ROUNDINGPOWER    = m_window->presentation().roundingPower();
    const auto                      CORRECTIONOFFSET = (borderSize * (M_SQRT2 - 1) * std::max(2.0 - ROUNDINGPOWER, 0.0));
    const auto                      OUTERROUND       = ROUNDINGBASE.expanded(borderSize - CORRECTIONOFFSET) * pMonitor->m_scale;

    CBorderPassElement::SBorderData data;
    data.box           = windowBox;
    data.grad1         = GRADIENT.current;
    data.round         = ROUNDING;
    data.outerRound    = OUTERROUND;
    data.roundingPower = ROUNDINGPOWER;
    data.a             = a;
    data.borderSize    = borderSize;
    data.window        = m_window;

    if (GRADIENT.transitioning) {
        data.hasGrad2 = true;
        data.grad1    = GRADIENT.previous;
        data.grad2    = GRADIENT.current;
        data.lerp     = GRADIENT.progress;
    }

    Render::IHyprRenderer::addPassElement(ctx, makeUnique<CBorderPassElement>(data));
}

eDecorationType CHyprBorderDecoration::getDecorationType() {
    return DECORATION_BORDER;
}

void CHyprBorderDecoration::updateWindow(PHLWINDOW) {
    const auto EXTENT       = borderExtent();
    const auto SIZE         = borderSize();
    const bool SIZE_CHANGED = SIZE != m_lastBorderSize;
    m_lastBorderSize        = SIZE;

    if (EXTENT == m_lastBorderExtent) {
        // Two logical border sizes can render to the same width, but imply different negative gaps.
        if (SIZE_CHANGED && EXTENT > 0 && !m_window->layoutTarget()->floating()) {
            // Recompute the existing allocation even for a covering scrolling-maximized window.
            const auto                          WAS_QUEUED = Fullscreen::controller()->m_windowPosSettingQueued;
            const Hyprutils::Utils::CScopeGuard RESTORE([WAS_QUEUED] { Fullscreen::controller()->m_windowPosSettingQueued = WAS_QUEUED; });
            Fullscreen::controller()->m_windowPosSettingQueued = true;
            m_window->layoutTarget()->recalc();
        }
        return;
    }

    m_lastBorderExtent = EXTENT;

    Render::decorationPositioner()->repositionDeco(this);
}

void CHyprBorderDecoration::damageEntire() {
    if (!validMapped(m_window) || Fullscreen::controller()->isPresentedFullscreen(m_window.lock(), Fullscreen::FSMODE_FULLSCREEN))
        return;

    const auto PMONITOR   = m_window->presentation().monitor();
    const auto EXTENT     = Render::borderExtentInLogical(renderBorderSize(), PMONITOR ? PMONITOR->m_scale : 1.F);
    const auto GLOBAL_BOX = assignedBoxGlobal().expand(EXTENT - m_extents.topLeft.x);
    if (GLOBAL_BOX.w <= 0 || GLOBAL_BOX.h <= 0)
        return;

    const auto ROUNDING   = Math::SCornerRadii{m_window->presentation().rounding()}.max();
    const auto BORDERSIZE = EXTENT + 1;

    CRegion    borderRegion(GLOBAL_BOX);
    borderRegion.subtract(GLOBAL_BOX.copy().expand(-(BORDERSIZE + ROUNDING)));
    borderRegion.expand(2); // pad

    const CBox borderExtents = borderRegion.getExtents();

    for (auto const& m : State::monitorState()->monitors()) {
        const CBox monitorBox = {m->m_position, m->m_size};
        if (borderExtents.intersection(monitorBox).empty())
            continue;

        if (!Render::renderer()->shouldRenderWindow(m_window.lock(), m)) {
            const CRegion monitorRegion(monitorBox);
            borderRegion.subtract(monitorRegion);
        }
    }

    Render::renderer()->damageRegion(borderRegion);
}

eDecorationLayer CHyprBorderDecoration::getDecorationLayer() {
    return DECORATION_LAYER_OVER;
}

uint64_t CHyprBorderDecoration::getDecorationFlags() {
    static auto PPARTOFWINDOW = CConfigValue<Config::BOOL>("decoration:border_part_of_window");

    return *PPARTOFWINDOW && !doesntWantBorders() ? DECORATION_PART_OF_MAIN_WINDOW : 0;
}

std::string CHyprBorderDecoration::getDisplayName() {
    return "Border";
}

void CHyprBorderDecoration::initializeAnimations() {
    m_gradient.initializeAnimations(m_window.lock(), self(), "border", "borderangle");
}

void CHyprBorderDecoration::updateState() {
    const auto PWINDOW = m_window.lock();
    if (!PWINDOW)
        return;

    invalidateBorderSize();

    m_gradient.setTarget(colorFor(PWINDOW, PWINDOW == Desktop::focusState()->window()));
}

Config::CGradientValueData CHyprBorderDecoration::colorFor(PHLWINDOW window, bool active) {
    static auto PACTIVECOL              = CConfigValue<Config::IComplexConfigValue>("general:col.active_border");
    static auto PINACTIVECOL            = CConfigValue<Config::IComplexConfigValue>("general:col.inactive_border");
    static auto PNOGROUPACTIVECOL       = CConfigValue<Config::IComplexConfigValue>("general:col.nogroup_border_active");
    static auto PNOGROUPINACTIVECOL     = CConfigValue<Config::IComplexConfigValue>("general:col.nogroup_border");
    static auto PGROUPACTIVECOL         = CConfigValue<Config::IComplexConfigValue>("group:col.border_active");
    static auto PGROUPINACTIVECOL       = CConfigValue<Config::IComplexConfigValue>("group:col.border_inactive");
    static auto PGROUPACTIVELOCKEDCOL   = CConfigValue<Config::IComplexConfigValue>("group:col.border_locked_active");
    static auto PGROUPINACTIVELOCKEDCOL = CConfigValue<Config::IComplexConfigValue>("group:col.border_locked_inactive");

    auto* const ACTIVECOL              = sc<Config::CGradientValueData*>(PACTIVECOL.ptr());
    auto* const INACTIVECOL            = sc<Config::CGradientValueData*>(PINACTIVECOL.ptr());
    auto* const NOGROUPACTIVECOL       = sc<Config::CGradientValueData*>(PNOGROUPACTIVECOL.ptr());
    auto* const NOGROUPINACTIVECOL     = sc<Config::CGradientValueData*>(PNOGROUPINACTIVECOL.ptr());
    auto* const GROUPACTIVECOL         = sc<Config::CGradientValueData*>(PGROUPACTIVECOL.ptr());
    auto* const GROUPINACTIVECOL       = sc<Config::CGradientValueData*>(PGROUPINACTIVECOL.ptr());
    auto* const GROUPACTIVELOCKEDCOL   = sc<Config::CGradientValueData*>(PGROUPACTIVELOCKEDCOL.ptr());
    auto* const GROUPINACTIVELOCKEDCOL = sc<Config::CGradientValueData*>(PGROUPINACTIVELOCKEDCOL.ptr());

    const bool  GROUPLOCKED = window->grouping().group() ? window->grouping().group()->locked() || Desktop::windowState()->groupsLocked() : Desktop::windowState()->groupsLocked();
    if (active) {
        const auto* const ACTIVECOLOR = !window->grouping().group() ? (!(window->grouping().rules() & Desktop::View::GROUP_DENY) ? ACTIVECOL : NOGROUPACTIVECOL) :
                                                                      (GROUPLOCKED ? GROUPACTIVELOCKEDCOL : GROUPACTIVECOL);
        return window->m_ruleApplicator->activeBorderColor().valueOr(*ACTIVECOLOR);
    }

    const auto* const INACTIVECOLOR = !window->grouping().group() ? (!(window->grouping().rules() & Desktop::View::GROUP_DENY) ? INACTIVECOL : NOGROUPINACTIVECOL) :
                                                                    (GROUPLOCKED ? GROUPINACTIVELOCKEDCOL : GROUPINACTIVECOL);
    return window->m_ruleApplicator->inactiveBorderColor().valueOr(*INACTIVECOLOR);
}

void CHyprBorderDecoration::onWindowMap() {
    m_gradient.onWindowMap();
}

void CHyprBorderDecoration::onWindowFocus() {
    m_gradient.onWindowFocus();
}

int CHyprBorderDecoration::borderSize() const {
    if (!m_borderSizeCacheDirty)
        return m_cachedBorderSize;

    const auto PWINDOW = m_window.lock();
    if (!PWINDOW)
        return 0;

    if ((PWINDOW->m_workspace && Fullscreen::controller()->getFullscreenModes(PWINDOW).internal == Fullscreen::FSMODE_FULLSCREEN) ||
        !PWINDOW->m_ruleApplicator->decorate().valueOrDefault()) {
        m_cachedBorderSize     = 0;
        m_borderSizeCacheDirty = false;
        return 0;
    }

    static auto PBORDERSIZE = CConfigValue<Config::INTEGER>("general:border_size");

    m_cachedBorderSize     = PWINDOW->m_ruleApplicator->borderSize().valueOr(*PBORDERSIZE);
    m_borderSizeCacheDirty = false;
    return m_cachedBorderSize;
}

void CHyprBorderDecoration::invalidateBorderSize() {
    m_borderSizeCacheDirty = true;
}

int CHyprBorderDecoration::renderBorderSize() const {
    const auto PWINDOW = m_window.lock();
    if (!PWINDOW || PWINDOW->backend().traits().suggestsNoBorder || !PWINDOW->m_ruleApplicator->decorate().valueOrDefault() ||
        (PWINDOW->presentation().workspace() && Fullscreen::controller()->isPresentedFullscreen(PWINDOW, Fullscreen::FSMODE_FULLSCREEN)))
        return 0;

    static auto PBORDERSIZE = CConfigValue<Config::INTEGER>("general:border_size");
    return PWINDOW->m_ruleApplicator->borderSize().valueOr(*PBORDERSIZE);
}

double CHyprBorderDecoration::borderExtent() const {
    if (doesntWantBorders())
        return 0;

    const auto PMONITOR = m_window->m_monitor.lock();
    return Render::borderExtentInLogical(borderSize(), PMONITOR ? PMONITOR->m_scale : 1.F);
}

bool CHyprBorderDecoration::doesntWantBorders() const {
    return m_window->backend().traits().suggestsNoBorder || borderSize() == 0 || !m_window->m_ruleApplicator->decorate().valueOrDefault();
}
