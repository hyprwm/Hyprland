#include "Damage.hpp"
#include "SurfaceDamage.hpp"
#include "SurfaceUV.hpp"
#include "../config/ConfigValue.hpp"
#include "../debug/log/Logger.hpp"
#include "../desktop/view/LayerSurface.hpp"
#include "../desktop/view/Subsurface.hpp"
#include "../desktop/view/WLSurface.hpp"
#include "../desktop/view/window/Window.hpp"
#include "../desktop/view/window/WindowEffectsController.hpp"
#include "../desktop/view/window/WindowPresentation.hpp"
#include "Monitor.hpp"
#include "../protocols/core/Compositor.hpp"
#include "../protocols/core/Subcompositor.hpp"
#include "../state/MonitorState.hpp"
#include <algorithm>
#include <cmath>

using namespace Desktop::View;

void Monitor::Damage::surface(SP<CWLSurfaceResource> pSurface, double x, double y, double scale) {
    if (!pSurface)
        return; // wut?

    const auto WLSURF = Desktop::View::CWLSurface::fromResource(pSurface);
    if (!WLSURF) {
        LOG(Log::ERR, "BUG THIS: No CWLSurface for surface in damageSurface!!!");
        return;
    }

    const auto SURFACE_BOX = WLSURF->getSurfaceBoxGlobal();

    // hack: schedule frame events
    if (!pSurface->m_current.callbacks.empty() && SURFACE_BOX && !SURFACE_BOX->empty()) {
        for (auto const& m : State::monitorState()->monitors()) {
            if (!m->m_output)
                continue;

            if (SURFACE_BOX->overlaps(m->logicalBox()))
                m->scheduleFrame(Aquamarine::IOutput::AQ_SCHEDULE_NEEDS_FRAME);
        }
    }

    CRegion damage = WLSURF->computeDamage(SURFACE_BOX);
    if (damage.empty())
        return;

    if (scale != 1.0)
        damage.scale(scale);

    Vector2D position = {x, y};
    if (const auto SUBSURFACE = Desktop::View::CSubsurface::fromView(WLSURF->view())) {
        const auto PROJECTION = SUBSURFACE->renderScale();
        if (PROJECTION != Vector2D{1, 1}) {
            // Match the window-local offset and size used by CSurfacePassElement.
            position += SUBSURFACE->coordsRelativeToParent() * (PROJECTION - Vector2D{1, 1});
            damage.scale(PROJECTION);
            clipSurfaceDamage(damage, pSurface->m_current.size * PROJECTION);
        }
    }
    const auto EXTENTS = damage.getExtents().translate(position);

    for (auto const& m : State::monitorState()->monitors()) {
        if (!m->m_output)
            continue;
        if (!EXTENTS.overlaps(m->logicalBox()))
            continue;

        m->addDamage(surfaceDamageToPixels(damage, position - m->m_position, m->m_scale));
    }

    static auto PLOGDAMAGE = CConfigValue<Config::BOOL>("debug:log_damage");

    if (*PLOGDAMAGE)
        LOG(Log::DEBUG, "Damage: Surface (extents): xy: {}, {} wh: {}, {}", EXTENTS.x, EXTENTS.y, EXTENTS.w, EXTENTS.h);
}

void Monitor::Damage::window(PHLWINDOW pWindow, bool forceFull) {
    CBox       windowBox        = pWindow->getFullWindowBoundingBox();
    const auto PWINDOWWORKSPACE = pWindow->presentation().workspace();
    if (PWINDOWWORKSPACE && PWINDOWWORKSPACE->m_renderOffset->isBeingAnimated() && !(pWindow->m_state & WINDOW_STATE_PINNED))
        windowBox.translate(PWINDOWWORKSPACE->m_renderOffset->value());
    windowBox.translate(pWindow->presentation().floatingOffset());
    windowBox = pWindow->effects().transformBoxForDamage(windowBox);

    for (auto const& m : State::monitorState()->monitors()) {
        if (forceFull || pWindow->presentation().visibleOn(m)) { // only damage if window is rendered on monitor
            CBox fixedDamageBox = {windowBox.x - m->m_position.x, windowBox.y - m->m_position.y, windowBox.width, windowBox.height};
            fixedDamageBox.scale(m->m_scale).round();
            m->addDamage(fixedDamageBox);
        }
    }

    static auto PLOGDAMAGE = CConfigValue<Config::BOOL>("debug:log_damage");

    if (*PLOGDAMAGE)
        LOG(Log::DEBUG, "Damage: Window ({}): xy: {}, {} wh: {}, {}", pWindow->metadata().title(), windowBox.x, windowBox.y, windowBox.width, windowBox.height);
}

void Monitor::Damage::monitor(PHLMONITOR pMonitor) {
    if (!pMonitor || pMonitor->isMirror())
        return;

    CBox fullBox = {0, 0, INT16_MAX, INT16_MAX};
    pMonitor->addDamage(fullBox);

    static auto PLOGDAMAGE = CConfigValue<Config::BOOL>("debug:log_damage");

    if (*PLOGDAMAGE)
        LOG(Log::DEBUG, "Damage: Monitor {}", pMonitor->m_name);
}

void Monitor::Damage::box(const CBox& box, bool skipFrameSchedule) {
    for (auto const& m : State::monitorState()->monitors()) {
        if (m->isMirror())
            continue; // don't damage mirrors traditionally

        if (!skipFrameSchedule) {
            CBox monitorBox = box.copy().translate(-m->m_position).scale(m->m_scale).round();
            m->addDamage(monitorBox);
        }
    }

    static auto PLOGDAMAGE = CConfigValue<Config::BOOL>("debug:log_damage");

    if (*PLOGDAMAGE)
        LOG(Log::DEBUG, "Damage: Box: xy: {}, {} wh: {}, {}", box.x, box.y, box.w, box.h);
}

void Monitor::Damage::region(const CRegion& rg) {
    rg.forEachRect([](const auto& RECT) { box(CBox{RECT.x1, RECT.y1, RECT.x2 - RECT.x1, RECT.y2 - RECT.y1}); });
}

void Monitor::Damage::regionDiff(const CRegion& oldRegion, const CRegion& newRegion, const CBox& surfaceBox, const Vector2D& scale, const std::optional<CBox>& clipBox,
                                 PHLMONITOR targetMonitor) {
    if (pixman_region32_equal(oldRegion.pixman(), newRegion.pixman()))
        return;

    CRegion changedRegion = oldRegion.copy();
    changedRegion.subtract(newRegion);
    CRegion addedRegion = newRegion.copy();
    addedRegion.subtract(oldRegion);
    changedRegion.add(addedRegion);

    if (changedRegion.empty())
        return;

    static auto PLOGDAMAGE = CConfigValue<Config::BOOL>("debug:log_damage");
    const CBox  clip       = clipBox.value_or(CBox{{}, surfaceBox.size()});
    changedRegion.forEachRect([&surfaceBox, &scale, &clip, &targetMonitor](const auto& rect) {
        const CBox scaled{rect.x1 * scale.x, rect.y1 * scale.y, (rect.x2 - rect.x1) * scale.x, (rect.y2 - rect.y1) * scale.y};
        auto       clipped = scaled.intersection(clip);
        if (clipped.empty())
            return;

        clipped.translate(surfaceBox.pos());
        const auto damageOnMonitor = [&clipped, &surfaceBox](const PHLMONITOR& m) {
            if (m->isMirror())
                return;

            CBox damageBox = pixelBoxForLogical(clipped.copy().translate(-m->m_position), m->m_scale);
            if (std::floor(m->m_scale) != m->m_scale) {
                // Account for independent rounding of surfaceBox origin and local offsets in the renderer:
                // round(origin * s) + ceil(relEnd * s) can exceed ceil((origin + relEnd) * s) by 1px.
                const Vector2D surfOriginPx = ((surfaceBox.pos() - m->m_position) * m->m_scale).round();
                const Vector2D relStart     = clipped.pos() - surfaceBox.pos();
                const Vector2D relEnd       = relStart + clipped.size();
                const double   x1           = std::min(damageBox.x, surfOriginPx.x + std::floor(relStart.x * m->m_scale));
                const double   y1           = std::min(damageBox.y, surfOriginPx.y + std::floor(relStart.y * m->m_scale));
                const double   x2           = std::max(damageBox.x + damageBox.w, surfOriginPx.x + std::ceil(relEnd.x * m->m_scale));
                const double   y2           = std::max(damageBox.y + damageBox.h, surfOriginPx.y + std::ceil(relEnd.y * m->m_scale));
                damageBox                   = {x1, y1, std::max(0.0, x2 - x1), std::max(0.0, y2 - y1)};
            }

            if (!damageBox.empty())
                m->addDamage(damageBox);
        };

        if (targetMonitor)
            damageOnMonitor(targetMonitor);
        else {
            for (auto const& m : State::monitorState()->monitors()) {
                damageOnMonitor(m);
            }
        }

        if (*PLOGDAMAGE)
            LOG(Log::DEBUG, "Damage: Box: xy: {}, {} wh: {}, {}", clipped.x, clipped.y, clipped.w, clipped.h);
    });
}

void Monitor::Damage::backgroundEffect(SP<Desktop::View::CWLSurface> hlSurface, const CRegion& oldBlurRegion, const CRegion& newBlurRegion, bool hadBackgroundEffect,
                                       bool destroyed) {
    if (!hlSurface)
        return;

    const auto surfaceBox = hlSurface->getSurfaceBoxGlobal();
    if (!surfaceBox.has_value())
        return;

    const auto pWindow     = Desktop::View::CWindow::fromView(hlSurface->view());
    const bool transformed = pWindow && pWindow->effects().hasActiveTransformers();
    if (destroyed) {
        box(transformed ? pWindow->effects().transformBoxForDamage(*surfaceBox) : *surfaceBox);
        return;
    }

    static auto PSHADERBLURBLEND = CConfigValue<Config::BOOL>("render:use_shader_blur_blend");

    const bool  emptyToggled = oldBlurRegion.empty() != newBlurRegion.empty();
    if (transformed) {
        if (!hadBackgroundEffect || emptyToggled)
            box(pWindow->effects().transformBoxForDamage(*surfaceBox));
        return;
    }

    const bool wholeSurfaceBlur    = *PSHADERBLURBLEND || (hlSurface->small() && !hlSurface->m_fillIgnoreSmall);
    const bool blurChangesWholeBox = wholeSurfaceBlur && emptyToggled;

    if (!hadBackgroundEffect || blurChangesWholeBox)
        box(*surfaceBox);
    else
        regionDiff(oldBlurRegion, newBlurRegion, *surfaceBox);
}

static CRegion clipVisibleMask(const CRegion& region, const CBox& bufferBox) {
    CRegion clipped = region.copy();
    clipped.intersect(bufferBox);
    if (!clipped.empty())
        clipped.expand(1);
    return clipped;
}

static CBox projectedSurfaceBox(SP<Desktop::View::CSubsurface> subsurface, const CBox& rawBox) {
    if (!subsurface)
        return rawBox;

    CBox       projected  = {rawBox.x, rawBox.y, std::max(rawBox.w, 2.0), std::max(rawBox.h, 2.0)};
    const auto PROJECTION = subsurface->renderScale();
    if (PROJECTION != Vector2D{1.0, 1.0}) {
        projected.translate(subsurface->coordsRelativeToParent() * (PROJECTION - Vector2D{1.0, 1.0}));
        projected.w *= PROJECTION.x;
        projected.h *= PROJECTION.y;
    }
    return projected;
}

static bool isSquishedSubsurface(SP<Desktop::View::CSubsurface> subsurface, SP<CWLSurfaceResource> rawSurface, const CBox& rawBox) {
    if (!subsurface)
        return false;

    if (rawBox.w < 2.0 || rawBox.h < 2.0 || subsurface->renderScale() != Vector2D{1.0, 1.0})
        return true;

    const auto localPos = subsurface->coordsRelativeToParent();
    if (const auto parentWindow = subsurface->windowParent()) {
        const auto parentSize = parentWindow->size(Desktop::View::IGeometric::GEOMETRIC_CURRENT);
        return localPos.x + rawBox.width > parentSize.x || localPos.y + rawBox.height > parentSize.y;
    }

    if (rawSurface && rawSurface->m_role && rawSurface->m_role->role() == SURFACE_ROLE_SUBSURFACE) {
        const auto subRole = dc<CSubsurfaceRole*>(rawSurface->m_role.get());
        if (subRole && subRole->m_subsurface) {
            const auto rootHl = Desktop::View::CWLSurface::fromResource(subRole->m_subsurface->t1Parent());
            if (const auto parentLS = rootHl ? Desktop::View::CLayerSurface::fromView(rootHl->view()) : nullptr) {
                const auto parentSize = parentLS->size(Desktop::View::IGeometric::GEOMETRIC_CURRENT);
                return localPos.x + rawBox.width > parentSize.x || localPos.y + rawBox.height > parentSize.y;
            }
        }
    }

    return false;
}

void Monitor::Damage::hyprlandSurfaceVisibleRegion(SP<Desktop::View::CWLSurface> surface, const CRegion& prevVisibleRegion, const CRegion& newVisibleRegion, bool forceFullDamage) {
    if (!surface)
        return;

    const auto surfaceBox = surface->getSurfaceBoxGlobal();
    if (!surfaceBox.has_value())
        return;

    const auto view       = surface->view();
    const auto subsurface = Desktop::View::CSubsurface::fromView(view);
    if (forceFullDamage) {
        box(projectedSurfaceBox(subsurface, *surfaceBox));
        return;
    }

    const auto rawSurface = surface->resource();
    if (surface->small() || isSquishedSubsurface(subsurface, rawSurface, *surfaceBox)) {
        box(projectedSurfaceBox(subsurface, *surfaceBox));
        return;
    }

    if (!rawSurface || rawSurface->m_current.bufferSize.x <= 0 || rawSurface->m_current.bufferSize.y <= 0)
        return;

    const auto&   cur = rawSurface->m_current;
    const CBox    bufferBox{Vector2D(), cur.bufferSize};
    const bool    oldUnrestricted = prevVisibleRegion.empty();
    const bool    newUnrestricted = newVisibleRegion.empty();
    const CRegion clippedOld      = oldUnrestricted ? CRegion{} : clipVisibleMask(prevVisibleRegion, bufferBox);
    const CRegion clippedNew      = newUnrestricted ? CRegion{} : clipVisibleMask(newVisibleRegion, bufferBox);

    if (!oldUnrestricted && !newUnrestricted && pixman_region32_equal(clippedOld.pixman(), clippedNew.pixman()))
        return;

    const auto pWindow = subsurface ? subsurface->windowParent() : Desktop::View::CWindow::fromView(view);
    const auto pLS     = Desktop::View::CLayerSurface::fromView(view);
    const bool main    = !subsurface && pWindow != nullptr;

    for (auto const& m : State::monitorState()->monitors()) {
        if (m->isMirror())
            continue;

        const CBox localBox = surfaceBox->copy().translate(-m->m_position);
        const CBox projBox  = localBox.copy().scale(m->m_scale).round();
        if (projBox.w <= 0 || projBox.h <= 0)
            continue;

        const bool     misalignedFSV1 = Monitor::isMisalignedFSV1(pWindow, pLS, rawSurface, m, projBox.size());
        const auto     uv             = Monitor::calculateSurfaceUV(pWindow, rawSurface, m, main, projBox.size(), misalignedFSV1);
        const auto     uvExtent       = uv.bottomRight - uv.topLeft;
        const Vector2D uvMin          = uv.topLeft * cur.bufferSize;
        const Vector2D uvMax          = uv.bottomRight * cur.bufferSize;
        const bool     validUV = uvExtent.x > 0.0 && uvExtent.y > 0.0 && std::isfinite(uvMin.x) && std::isfinite(uvMin.y) && std::isfinite(uvMax.x) && std::isfinite(uvMax.y) &&
            std::abs(uvMin.x) < 1e8 && std::abs(uvMin.y) < 1e8 && std::abs(uvMax.x) < 1e8 && std::abs(uvMax.y) < 1e8;

        if (validUV) {
            const double   x1 = std::floor(uvMin.x);
            const double   y1 = std::floor(uvMin.y);
            const double   x2 = std::ceil(uvMax.x);
            const double   y2 = std::ceil(uvMax.y);
            const CBox     unrestrictedBox{x1, y1, std::max(0.0, x2 - x1), std::max(0.0, y2 - y1)};

            CRegion        oldRegion = oldUnrestricted ? CRegion{unrestrictedBox} : clippedOld.copy();
            CRegion        newRegion = newUnrestricted ? CRegion{unrestrictedBox} : clippedNew.copy();
            const Vector2D uvOffset  = -uvMin;
            oldRegion.translate(uvOffset);
            newRegion.translate(uvOffset);

            const Vector2D projLogicalSize = projBox.size() / m->m_scale;
            const Vector2D scale           = projLogicalSize / (uvExtent * cur.bufferSize);
            regionDiff(oldRegion, newRegion, *surfaceBox, scale, CBox{{}, projLogicalSize}, m);
        } else {
            const CBox fullDamage = Monitor::pixelBoxForLogical(localBox, m->m_scale);
            if (!fullDamage.empty())
                m->addDamage(fullDamage);
        }
    }
}

void Monitor::Damage::mirrorsWith(PHLMONITOR pMonitor, const CRegion& pRegion) {
    for (auto const& mirror : pMonitor->m_mirrors) {
        const auto monitor = mirror.lock();
        if (!monitor)
            continue;

        // transform the damage here, so it won't get clipped by the monitor damage ring
        CRegion transformed{pRegion};

        // we want to transform to the same box as in CHyprOpenGLImpl::renderMirrored
        double scale  = std::min(monitor->m_transformedSize.x / pMonitor->m_transformedSize.x, monitor->m_transformedSize.y / pMonitor->m_transformedSize.y);
        CBox   monbox = {0, 0, pMonitor->m_transformedSize.x * scale, pMonitor->m_transformedSize.y * scale};
        monbox.x      = (monitor->m_transformedSize.x - monbox.w) / 2;
        monbox.y      = (monitor->m_transformedSize.y - monbox.h) / 2;

        transformed.scale(scale);
        transformed.translate(Vector2D(monbox.x, monbox.y));

        monitor->addDamage(transformed);
        monitor->scheduleFrame(Aquamarine::IOutput::AQ_SCHEDULE_DAMAGE);
    }
}
