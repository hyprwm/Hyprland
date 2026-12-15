#include "CHyprDropShadowDecoration.hpp"
#include "../../desktop/view/window/WindowPresentation.hpp"

#include <algorithm>
#include "../../Compositor.hpp"
#include "../../config/ConfigValue.hpp"
#include "../../desktop/state/FocusState.hpp"
#include "../pass/ShadowPassElement.hpp"
#include "../Renderer.hpp"
#include "../WindowRenderPresentation.hpp"
#include "../pass/RectPassElement.hpp"
#include "../pass/TextureMatteElement.hpp"
#include "../../state/MonitorState.hpp"
#include "../../desktop/view/window/Window.hpp"

CHyprDropShadowDecoration::CHyprDropShadowDecoration(PHLWINDOW pWindow) : IHyprWindowDecoration(pWindow), m_window(pWindow) {
    ;
}

eDecorationType CHyprDropShadowDecoration::getDecorationType() {
    return DECORATION_SHADOW;
}

SDecorationPositioningInfo CHyprDropShadowDecoration::getPositioningInfo() {
    SDecorationPositioningInfo info;
    info.policy         = DECORATION_POSITION_ABSOLUTE;
    info.desiredExtents = m_extents;
    info.edges          = DECORATION_EDGE_BOTTOM | DECORATION_EDGE_LEFT | DECORATION_EDGE_RIGHT | DECORATION_EDGE_TOP;

    m_reportedExtents = m_extents;
    return info;
}

void CHyprDropShadowDecoration::onPositioningReply(const SDecorationPositioningReply& reply) {
    updateWindow(m_window.lock());
}

uint64_t CHyprDropShadowDecoration::getDecorationFlags() {
    return DECORATION_NON_SOLID;
}

std::string CHyprDropShadowDecoration::getDisplayName() {
    return "Drop Shadow";
}

void CHyprDropShadowDecoration::initializeAnimations() {
    m_gradient.initializeAnimations(m_window.lock(), self(), "fadeShadow", "shadowangle");
}

void CHyprDropShadowDecoration::updateState() {
    static auto PSHADOWCOL         = CConfigValue<Config::IComplexConfigValue>("decoration:shadow:color");
    static auto PSHADOWCOLINACTIVE = CConfigValue<Config::IComplexConfigValue>("decoration:shadow:color_inactive");

    const auto  PWINDOW = m_window.lock();
    if (!PWINDOW)
        return;

    const auto TRAITS = PWINDOW->backend().traits();
    if (TRAITS.overrideRedirect || TRAITS.suggestsNoBorder) {
        m_gradient.setTarget(Config::CGradientValueData{CHyprColor(0, 0, 0, 0)}, false);
        return;
    }

    auto* const SHADOWCOL         = sc<Config::CGradientValueData*>(PSHADOWCOL.ptr());
    auto* const SHADOWCOLINACTIVE = sc<Config::CGradientValueData*>(PSHADOWCOLINACTIVE.ptr());
    if (PWINDOW == Desktop::focusState()->window()) {
        m_gradient.setTarget(*SHADOWCOL);
        return;
    }

    m_gradient.setTarget(PSHADOWCOLINACTIVE.setByUser() ? *SHADOWCOLINACTIVE : *SHADOWCOL);
}

void CHyprDropShadowDecoration::onWindowMap() {
    m_gradient.onWindowMap();
}

void CHyprDropShadowDecoration::onWindowFocus() {
    m_gradient.onWindowFocus();
}

void CHyprDropShadowDecoration::damageEntire() {
    static auto PSHADOWS = CConfigValue<Config::BOOL>("decoration:shadow:enabled");

    if (!(*PSHADOWS))
        return; // disabled

    const auto PWINDOW = m_window.lock();
    const auto pos     = PWINDOW->position(Desktop::View::IGeometric::GEOMETRIC_CURRENT);
    const auto size    = PWINDOW->size(Desktop::View::IGeometric::GEOMETRIC_CURRENT);

    CBox       shadowBox = {pos.x - m_extents.topLeft.x, pos.y - m_extents.topLeft.y, size.x + m_extents.topLeft.x + m_extents.bottomRight.x,
                            size.y + m_extents.topLeft.y + m_extents.bottomRight.y};

    const auto PWORKSPACE  = PWINDOW->presentation().workspace();
    const auto applyOffset = [&](CBox& b) {
        if (PWORKSPACE && PWORKSPACE->m_renderOffset->isBeingAnimated() && !(PWINDOW->m_state & Desktop::View::WINDOW_STATE_PINNED))
            b.translate(PWORKSPACE->m_renderOffset->value());
        b.translate(PWINDOW->presentation().floatingOffset());
    };

    applyOffset(shadowBox);

    CRegion shadowRegion(shadowBox);

    for (auto const& m : State::monitorState()->monitors()) {
        if (!Render::renderer()->shouldRenderWindow(PWINDOW, m)) {
            const CRegion monitorRegion({m->m_position, m->m_size});
            shadowRegion.subtract(monitorRegion);
        }
    }

    Render::renderer()->damageRegion(shadowRegion);
}

void CHyprDropShadowDecoration::updateWindow(PHLWINDOW pWindow) {
    const auto PWINDOW = m_window.lock();

    m_lastWindowPos  = PWINDOW->position(Desktop::View::IGeometric::GEOMETRIC_CURRENT);
    m_lastWindowSize = PWINDOW->size(Desktop::View::IGeometric::GEOMETRIC_CURRENT);

    m_lastWindowBox          = {m_lastWindowPos.x, m_lastWindowPos.y, m_lastWindowSize.x, m_lastWindowSize.y};
    m_lastWindowBoxWithDecos = Render::decorationPositioner()->getBoxWithIncludedDecos(pWindow);
}

void CHyprDropShadowDecoration::draw(Render::CRenderContext& ctx, PHLMONITOR pMonitor, float const& a, const Render::SWindowRenderPresentation& presentation) {
    const auto SELF = dynamicPointerCast<CHyprDropShadowDecoration>(self());
    if (!SELF)
        return;

    CShadowPassElement::SShadowData data;
    data.deco         = SELF;
    data.a            = a;
    data.presentation = presentation;
    Render::IHyprRenderer::addPassElement(ctx, makeUnique<CShadowPassElement>(data));
}

bool CHyprDropShadowDecoration::canRender(PHLMONITOR pMonitor) {
    static auto PSHADOWS = CConfigValue<Config::BOOL>("decoration:shadow:enabled");
    if (!(*PSHADOWS))
        return false; // disabled

    const auto PWINDOW = m_window.lock();

    if (!validMapped(PWINDOW))
        return false;

    {
        static constexpr auto HAS_ALPHA = [](const auto& c) { return c.a > 0.001f; };
        const auto            GRADIENT  = m_gradient.renderState();
        if (std::none_of(GRADIENT.current.m_colors.begin(), GRADIENT.current.m_colors.end(), HAS_ALPHA)) {
            if (!GRADIENT.transitioning)
                return false;
            if (std::none_of(GRADIENT.previous.m_colors.begin(), GRADIENT.previous.m_colors.end(), HAS_ALPHA))
                return false;
        }
    }

    if (!PWINDOW->m_ruleApplicator->decorate().valueOrDefault())
        return false;

    if (PWINDOW->m_ruleApplicator->noShadow().valueOrDefault())
        return false;

    return true;
}

SShadowRenderData CHyprDropShadowDecoration::getRenderData(Render::CRenderContext& ctx, PHLMONITOR pMonitor, float const& a,
                                                           const Render::SWindowRenderPresentation& presentation) {
    if (!canRender(pMonitor))
        return {};

    const auto  PWINDOW = m_window.lock();

    static auto PSHADOWSIZE   = CConfigValue<Config::INTEGER>("decoration:shadow:range");
    static auto PSHADOWSCALE  = CConfigValue<Config::FLOAT>("decoration:shadow:scale");
    static auto PSHADOWOFFSET = CConfigValue<Config::VEC2>("decoration:shadow:offset");

    const auto  BORDERSIZE       = PWINDOW->presentation().borderSize();
    const auto  ROUNDINGBASE     = Math::SCornerRadii{PWINDOW->presentation().rounding()};
    const auto  ROUNDINGPOWER    = PWINDOW->presentation().roundingPower();
    const auto  CORRECTIONOFFSET = (BORDERSIZE * (M_SQRT2 - 1) * std::max(2.0 - ROUNDINGPOWER, 0.0));
    const auto  ROUNDING         = ROUNDINGBASE.expanded(BORDERSIZE - CORRECTIONOFFSET);
    const auto  WORKSPACEOFFSET  = presentation.workspaceOffset;

    updateWindow(PWINDOW);

    // draw the shadow
    CBox fullBox = m_lastWindowBoxWithDecos;
    fullBox.translate(-pMonitor->m_position + WORKSPACEOFFSET);
    fullBox.x -= *PSHADOWSIZE;
    fullBox.y -= *PSHADOWSIZE;
    fullBox.w += 2 * *PSHADOWSIZE;
    fullBox.h += 2 * *PSHADOWSIZE;

    const float SHADOWSCALE = std::clamp(*PSHADOWSCALE, 0.f, 1.f);

    // scale the box in relation to the center of the box
    fullBox.scaleFromCenter(SHADOWSCALE).translate({(*PSHADOWOFFSET).x, (*PSHADOWOFFSET).y});

    // Build the rendered box in device pixels from the window box, so it lines up with the surface and border.
    const auto WINDOWORIGIN = m_lastWindowPos + WORKSPACEOFFSET + presentation.floatingOffset - pMonitor->m_position;
    const auto DECOEXTENTS  = Render::decorationPositioner()->getLocalBoxWithIncludedDecos(PWINDOW).extentsFrom({{}, m_lastWindowSize});
    CBox       renderBox    = CBox{WINDOWORIGIN, m_lastWindowSize}.scale(pMonitor->m_scale).round();
    renderBox.addExtents((DECOEXTENTS * pMonitor->m_scale).round());
    renderBox.expand(std::round(*PSHADOWSIZE * pMonitor->m_scale));
    renderBox.scaleFromCenter(SHADOWSCALE).translate(Vector2D{(*PSHADOWOFFSET).x, (*PSHADOWOFFSET).y} * pMonitor->m_scale).round();

    m_lastWindowPos += WORKSPACEOFFSET;
    m_extents = {
        .topLeft =
            {
                m_lastWindowPos.x - fullBox.x - pMonitor->m_position.x + 2,
                m_lastWindowPos.y - fullBox.y - pMonitor->m_position.y + 2,
            },
        .bottomRight =
            {
                fullBox.x + fullBox.width + pMonitor->m_position.x - m_lastWindowPos.x - m_lastWindowSize.x + 2,
                fullBox.y + fullBox.height + pMonitor->m_position.y - m_lastWindowPos.y - m_lastWindowSize.y + 2,
            },
    };

    if (fullBox.width < 1 || fullBox.height < 1)
        return {}; // don't draw invisible shadows

    ctx.m_data.currentWindow = m_window;

    return {
        .valid         = true,
        .fullBox       = renderBox,
        .rounding      = ROUNDING,
        .roundingPower = ROUNDINGPOWER,
        .size          = *PSHADOWSIZE,
    };
}

void CHyprDropShadowDecoration::reposition(Render::CRenderContext& ctx) {
    if (m_extents != m_reportedExtents)
        Render::decorationPositioner()->repositionDeco(this);

    ctx.m_data.currentWindow.reset();
}

// TODO remove
void CHyprDropShadowDecoration::render(Render::CRenderContext& ctx, PHLMONITOR pMonitor, float const& a, const Render::SWindowRenderPresentation& presentation) {
    auto data = getRenderData(ctx, pMonitor, a, presentation);
    if (!data.valid)
        return;

    const auto PWINDOW = m_window.lock();

    Render::renderer()->disableScissor();

    const auto GRADIENT = m_gradient.renderState();

    if (GRADIENT.transitioning)
        drawShadowInternal(ctx, data.fullBox, data.rounding * pMonitor->m_scale, data.roundingPower, data.size * pMonitor->m_scale, GRADIENT.previous, GRADIENT.current,
                           GRADIENT.progress, a, presentation);
    else
        drawShadowInternal(ctx, data.fullBox, data.rounding * pMonitor->m_scale, data.roundingPower, data.size * pMonitor->m_scale, GRADIENT.current, a, presentation);

    reposition(ctx);
}

eDecorationLayer CHyprDropShadowDecoration::getDecorationLayer() {
    return DECORATION_LAYER_BOTTOM;
}

void CHyprDropShadowDecoration::drawShadowInternal(Render::CRenderContext& ctx, const CBox& box, Math::SCornerRadii round, float roundingPower, int range,
                                                   const Config::CGradientValueData& grad, float a, const Render::SWindowRenderPresentation& presentation) {
    static auto PSHADOWSHARP = CConfigValue<Config::BOOL>("decoration:shadow:sharp");

    if (box.w < 1 || box.h < 1)
        return;

    Render::renderer()->blend(true);

    if (*PSHADOWSHARP) {
        CHyprColor flatColor = grad.m_colors.empty() ? CHyprColor(0, 0, 0, 0) : grad.m_colors[0];
        flatColor.a *= a;
        Render::renderer()->draw(ctx,
                                 CRectPassElement::SRectData{
                                     .box           = box,
                                     .color         = flatColor,
                                     .round         = round,
                                     .roundingPower = roundingPower,
                                 },
                                 box);
    } else
        Render::renderer()->drawShadow(ctx, box, round, roundingPower, range, grad, a, presentation);
}

void CHyprDropShadowDecoration::drawShadowInternal(Render::CRenderContext& ctx, const CBox& box, Math::SCornerRadii round, float roundingPower, int range,
                                                   const Config::CGradientValueData& grad1, const Config::CGradientValueData& grad2, float lerp, float a,
                                                   const Render::SWindowRenderPresentation& presentation) {
    static auto PSHADOWSHARP = CConfigValue<Config::BOOL>("decoration:shadow:sharp");

    if (box.w < 1 || box.h < 1)
        return;

    Render::renderer()->blend(true);

    if (*PSHADOWSHARP) {
        CHyprColor col1 = grad1.m_colors.empty() ? CHyprColor(0, 0, 0, 0) : grad1.m_colors[0];
        CHyprColor col2 = grad2.m_colors.empty() ? col1 : grad2.m_colors[0];
        CHyprColor flatColor =
            CHyprColor(col1.r + (col2.r - col1.r) * lerp, col1.g + (col2.g - col1.g) * lerp, col1.b + (col2.b - col1.b) * lerp, col1.a + (col2.a - col1.a) * lerp);
        flatColor.a *= a;
        Render::renderer()->draw(ctx,
                                 CRectPassElement::SRectData{
                                     .box           = box,
                                     .color         = flatColor,
                                     .round         = round,
                                     .roundingPower = roundingPower,
                                 },
                                 box);
    } else
        Render::renderer()->drawShadow(ctx, box, round, roundingPower, range, grad1, grad2, lerp, a, presentation);
}
