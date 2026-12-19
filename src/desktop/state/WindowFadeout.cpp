#include "WindowFadeout.hpp"
#include "WindowState.hpp"
#include "../view/window/Window.hpp"
#include "../view/window/WindowPresentation.hpp"
#include "../../workspace/HLWorkspace.hpp"
#include "../../config/ConfigValue.hpp"
#include "../../config/shared/animation/AnimationTree.hpp"
#include "../../animation/AnimationManager.hpp"
#include "../../fullscreen/FullscreenController.hpp"
#include "../../output/Monitor.hpp"
#include "../../output/MonitorWindowTransaction.hpp"
#include "../../render/Framebuffer.hpp"
#include "../../render/Renderer.hpp"
#include "../../render/Damage.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

using namespace Desktop;
using namespace Desktop::View;

static int windowZIndex(PHLWINDOW window) {
    const auto& WINDOWS = windowState()->windows();
    const auto  IT      = std::ranges::find(WINDOWS, window);
    return IT == WINDOWS.end() ? 0 : std::distance(WINDOWS.begin(), IT);
}

static bool shouldBlurWindow(PHLWINDOW window) {
    static auto PBLUR = CConfigValue<Config::BOOL>("decoration:blur:enabled");
    if (!*PBLUR)
        return false;

    if (window->m_ruleApplicator->noBlur().valueOrDefault() || window->m_ruleApplicator->RGBX().valueOrDefault() || window->presentation().opaque())
        return false;

    auto surface = window->wlSurface();
    if (surface && surface->m_hasBackgroundEffect)
        return !surface->m_blurRegion.empty();

    return true;
}

static void damageFadeoutMonitor(PHLMONITORREF monitor) {
    if (const auto MONITOR = monitor.lock(); MONITOR)
        Render::Damage::monitor(MONITOR);
}

template <typename T>
static void damageWeakFadeout(WP<T> fadeout) {
    if (const auto FADEOUT = fadeout.lock(); FADEOUT)
        damageFadeoutMonitor(FADEOUT->monitor());
}

SP<CWindowFadeout> CWindowFadeout::create(PHLWINDOW window, SP<Render::IFramebuffer> snapshot, float sourceAlpha, SP<Render::IFramebuffer> workspaceSnapshot) {
    static auto PBLURXRAY = CConfigValue<Config::BOOL>("decoration:blur:xray");

    if (!window || (!snapshot && !workspaceSnapshot))
        return nullptr;

    const auto MONITOR = window->m_monitor.lock();
    if (!MONITOR)
        return nullptr;

    auto fadeout                    = SP<CWindowFadeout>(new CWindowFadeout());
    fadeout->m_monitor              = MONITOR;
    fadeout->m_workspace            = window->m_workspace;
    fadeout->m_framebuffer          = snapshot;
    fadeout->m_workspaceFramebuffer = workspaceSnapshot;
    fadeout->m_zIndex               = windowZIndex(window);
    fadeout->m_sourcePos            = window->position(Desktop::View::IGeometric::GEOMETRIC_CURRENT) - MONITOR->m_position;
    fadeout->m_sourceSize           = window->size(Desktop::View::IGeometric::GEOMETRIC_CURRENT);
    fadeout->m_source               = {
        .type          = eFadeoutSource::WINDOW,
        .workspace     = window->m_workspace,
        .pinned        = window->isFloating() && (window->m_state & WINDOW_STATE_PINNED),
        .noScreenShare = window->m_ruleApplicator->noScreenShare().valueOrDefault(),
    };
    const bool OVERFULLSCREEN =
        window->isFloating() && window->shouldRenderOverFullscreen() && window->m_workspace && Fullscreen::controller()->hasFullscreen(window->m_workspace, true);
    fadeout->m_plane         = !window->isFloating() ? FADEOUT_PLANE_WINDOW_TILED : (OVERFULLSCREEN ? FADEOUT_PLANE_WINDOW_OVER_FULLSCREEN : FADEOUT_PLANE_WINDOW_FLOATING);
    fadeout->m_rounding      = window->presentation().surfaceRounding();
    fadeout->m_roundingPower = window->presentation().roundingPower();
    fadeout->m_blur          = shouldBlurWindow(window);
    fadeout->m_blurXray      = window->m_ruleApplicator->xray().valueOr(*PBLURXRAY != 0);

    static auto PDIMAROUND = CConfigValue<Config::FLOAT>("decoration:dim_around");
    if (*PDIMAROUND && window->m_ruleApplicator->dimAround().valueOrDefault())
        fadeout->m_effects.dimAroundAlpha = *PDIMAROUND;

    const auto ANIMCTX        = window->presentation().animateOut();
    fadeout->m_animationGoal  = CBox{ANIMCTX.pos.to, ANIMCTX.size.to};
    fadeout->m_noAnim         = window->m_ruleApplicator->noAnim().valueOrDefault();
    fadeout->m_noGeometryAnim = window->backend().traits().suggestsNoBorder;

    Animation::mgr()->createAnimation(window->position(IGeometric::GEOMETRIC_CURRENT), fadeout->m_realPosition, Config::animationTree()->getAnimationPropertyConfig("windowsOut"),
                                      AVARDAMAGE_NONE);
    Animation::mgr()->createAnimation(window->size(IGeometric::GEOMETRIC_CURRENT), fadeout->m_realSize, Config::animationTree()->getAnimationPropertyConfig("windowsOut"),
                                      AVARDAMAGE_NONE);
    Animation::mgr()->createAnimation(sourceAlpha, fadeout->m_alpha, Config::animationTree()->getAnimationPropertyConfig("fadeOut"), AVARDAMAGE_NONE);

    const WP<CWindowFadeout> WEAK = fadeout;
    fadeout->m_realPosition->setUpdateCallback([WEAK](auto) { damageWeakFadeout(WEAK); });
    fadeout->m_realSize->setUpdateCallback([WEAK](auto) { damageWeakFadeout(WEAK); });
    fadeout->m_alpha->setUpdateCallback([WEAK](auto) { damageWeakFadeout(WEAK); });

    if (!window->isFloating() && MONITOR->m_windowTransaction && MONITOR->m_windowTransaction->holdClosingWindow(fadeout))
        return fadeout;

    fadeout->startAnimation();

    return fadeout;
}

void CWindowFadeout::startAnimation() {
    const auto GOAL = std::exchange(m_animationGoal, std::nullopt);
    if (!GOAL)
        return;

    *m_realPosition = GOAL->pos();
    *m_realSize     = GOAL->size();
    *m_alpha        = 0.F;

    // Publication happens after the animation tick: disabled channels must not
    // leave the old snapshot over the replacement geometry for another frame.
    static auto PANIMATIONS = CConfigValue<Config::INTEGER>("animations:enabled");
    if (m_noAnim || !*PANIMATIONS || m_noGeometryAnim || !m_realPosition->enabled())
        m_realPosition->warp();
    if (m_noAnim || !*PANIMATIONS || m_noGeometryAnim || !m_realSize->enabled())
        m_realSize->warp();
    if (m_noAnim || !*PANIMATIONS || !m_alpha->enabled())
        m_alpha->warp();
    damageFadeoutMonitor(m_monitor);
}

void CWindowFadeout::discard() {
    m_animationGoal.reset();
    m_alpha->setValueAndWarp(0.F);
    m_realPosition->warp();
    m_realSize->warp();
    damageFadeoutMonitor(m_monitor);
}

PHLMONITORREF CWindowFadeout::monitor() const {
    return m_monitor;
}

eFadeoutPlane CWindowFadeout::plane() const {
    return m_plane;
}

int CWindowFadeout::zIndex() const {
    return m_zIndex;
}

CBox CWindowFadeout::renderBox() const {
    const auto MONITOR = m_monitor.lock();
    if (!MONITOR || m_sourceSize.x == 0 || m_sourceSize.y == 0)
        return {};

    const Vector2D SCALE = {m_realSize->value().x / m_sourceSize.x, m_realSize->value().y / m_sourceSize.y};

    return {((m_realPosition->value().x - MONITOR->m_position.x) * MONITOR->m_scale) - ((m_sourcePos.x * MONITOR->m_scale) * SCALE.x),
            ((m_realPosition->value().y - MONITOR->m_position.y) * MONITOR->m_scale) - ((m_sourcePos.y * MONITOR->m_scale) * SCALE.y), MONITOR->m_transformedSize.x * SCALE.x,
            MONITOR->m_transformedSize.y * SCALE.y};
}

float CWindowFadeout::alpha() const {
    return m_alpha->value();
}

bool CWindowFadeout::done() const {
    return !m_animationGoal && m_alpha->value() == 0.F && !m_alpha->isBeingAnimated() && !m_realPosition->isBeingAnimated() && !m_realSize->isBeingAnimated();
}

SFadeoutRenderEffects CWindowFadeout::effects() const {
    auto effects = m_effects;
    effects.dimAroundAlpha *= alpha();

    const auto MONITOR = m_monitor.lock();
    if (m_blur && MONITOR) {
        effects.preBlur = SFadeoutPreBlur{
            .box           = CBox{m_realPosition->value(), m_realSize->value()}.translate(-MONITOR->m_position).scale(MONITOR->m_scale).round(),
            .round         = m_rounding * MONITOR->m_scale,
            .roundingPower = m_roundingPower,
            .xray          = m_blurXray,
            .alpha         = std::sqrt(std::max(alpha(), 0.F)),
        };
    }

    return effects;
}
