#include "SurfaceUV.hpp"
#include "Monitor.hpp"
#include "../config/ConfigValue.hpp"
#include "../desktop/view/LayerSurface.hpp"
#include "../desktop/view/WLSurface.hpp"
#include "../desktop/view/window/Window.hpp"
#include "../desktop/view/window/WindowPresentation.hpp"
#include "../protocols/platform/core/Compositor.hpp"

#include <cmath>
#include <optional>

using namespace Monitor;

static std::optional<Vector2D> getSurfaceExpectedSize(PHLWINDOW pWindow, SP<CWLSurfaceResource> pSurface, PHLMONITOR pMonitor, bool main) {
    const auto CAN_USE_WINDOW = pWindow && main;
    const auto WINDOW_SIZE_MISALIGN =
        CAN_USE_WINDOW && pWindow->wlSurface() && pWindow->wlSurface()->resource() && pWindow->backend().reportedSize() != pWindow->wlSurface()->resource()->m_current.size;

    if (pSurface->m_current.viewport.hasDestination)
        return (pSurface->m_current.viewport.destination * pMonitor->m_scale).round();

    if (pSurface->m_current.viewport.hasSource)
        return (pSurface->m_current.viewport.source.size() * pMonitor->m_scale).round();

    if (WINDOW_SIZE_MISALIGN)
        return (pSurface->m_current.size * pMonitor->m_scale).round();

    if (CAN_USE_WINDOW)
        return (pWindow->backend().reportedSize() * pMonitor->m_scale).round();

    return std::nullopt;
}

bool Monitor::isMisalignedFSV1(PHLWINDOW pWindow, PHLLS pLS, SP<CWLSurfaceResource> pSurface, PHLMONITOR pMonitor, const Vector2D& projSize) {
    if (!pMonitor || !pSurface)
        return false;

    const bool INTERACTIVERESIZEINPROGRESS = pWindow && pWindow->isBeingInteractiveResized();
    const bool WINDOW_ANIMATING            = pWindow && pWindow->sizeAnimation() && pWindow->sizeAnimation()->isBeingAnimated();
    const bool LS_ANIMATING                = pLS && pLS->sizeAnimation() && pLS->sizeAnimation()->isBeingAnimated();

    return std::floor(pMonitor->m_scale) != pMonitor->m_scale /* Fractional */ && pSurface->m_current.scale == 1 /* fs protocol */ &&
        projSize != pSurface->m_current.bufferSize /* misaligned */ && DELTALESSTHAN(projSize.x, pSurface->m_current.bufferSize.x, 3) &&
        DELTALESSTHAN(projSize.y, pSurface->m_current.bufferSize.y, 3) /* off by one-or-two */ && !WINDOW_ANIMATING && !INTERACTIVERESIZEINPROGRESS && !LS_ANIMATING;
}

SSurfaceUV Monitor::calculateSurfaceUV(PHLWINDOW pWindow, SP<CWLSurfaceResource> pSurface, PHLMONITOR pMonitor, bool main, const Vector2D& projSize, bool fixMisalignedFSV1) {
    if (!pSurface || !pMonitor || (pWindow && pWindow->backend().isX11()))
        return {};

    static auto PEXPANDEDGES = CConfigValue<Config::INTEGER>("render:expand_undersized_textures");

    Vector2D    uvTL;
    Vector2D    uvBR        = Vector2D(1, 1);
    const auto& BUFFER_SIZE = pSurface->m_current.bufferSize;

    if (pSurface->m_current.viewport.hasSource && BUFFER_SIZE.x > 0 && BUFFER_SIZE.y > 0) {
        // we stretch it to dest. if no dest, to 1,1
        auto bufferSource = pSurface->m_current.viewport.source;

        // Viewporter spec order: 1. transform, 2. scale, 3. viewport
        Vector2D const trc = pSurface->m_current.transform % 2 == 1 ? Vector2D{BUFFER_SIZE.y, BUFFER_SIZE.x} : BUFFER_SIZE;
        bufferSource.scale(pSurface->m_current.scale);
        bufferSource.transform(Math::wlTransformToHyprutils(Math::invertTransform(pSurface->m_current.transform)), trc.x, trc.y);

        // calculate UV for the basic src_box. Assume dest == size. Scale to dest later
        uvTL = Vector2D(bufferSource.x / BUFFER_SIZE.x, bufferSource.y / BUFFER_SIZE.y);
        uvBR = Vector2D((bufferSource.x + bufferSource.width) / BUFFER_SIZE.x, (bufferSource.y + bufferSource.height) / BUFFER_SIZE.y);

        if (uvBR.x < 0.00001f || uvBR.y < 0.00001f) {
            uvTL = Vector2D();
            uvBR = Vector2D(1, 1);
        }
    }

    if (projSize != Vector2D{} && fixMisalignedFSV1 && BUFFER_SIZE.x > 0 && BUFFER_SIZE.y > 0) {
        // instead of nearest_neighbor (we will repeat / skip)
        // just cut off / expand surface
        const Vector2D PIXELASUV = Vector2D{1, 1} / BUFFER_SIZE;

        // compute MISALIGN from the adjusted UV coordinates.
        const Vector2D MISALIGNMENT = (uvBR - uvTL) * BUFFER_SIZE - projSize;

        if (MISALIGNMENT != Vector2D{})
            uvBR -= MISALIGNMENT * PIXELASUV;
    } else {
        // if the surface is smaller than our viewport, extend its edges.
        // this will break if later on xdg geometry is hit, but we really try
        // to let the apps know to NOT add CSD. Also if source is there.
        // there is no way to fix this if that's the case
        const auto MONITOR_WL_SCALE = std::ceil(pMonitor->m_scale);
        const bool SCALE_UNAWARE    = pMonitor->m_scale != 1.f && (MONITOR_WL_SCALE == pSurface->m_current.scale || !pSurface->m_current.viewport.hasDestination);
        const auto EXPECTED_SIZE    = getSurfaceExpectedSize(pWindow, pSurface, pMonitor, main).value_or((projSize * pMonitor->m_scale).round());

        const auto RATIO = projSize / EXPECTED_SIZE;
        if (!SCALE_UNAWARE || MONITOR_WL_SCALE == 1) {
            if (*PEXPANDEDGES && !SCALE_UNAWARE && (RATIO.x > 1 || RATIO.y > 1)) {
                const auto FIX = RATIO.clamp(Vector2D{1, 1}, Vector2D{1000000, 1000000});
                uvBR           = uvBR * FIX;
            }

            // FIXME: probably do this for in anims on all views...
            const auto SHOULD_SKIP = !pWindow || pWindow->presentation().animatingIn();
            if (!SHOULD_SKIP && (RATIO.x < 1 || RATIO.y < 1)) {
                const auto FIX = RATIO.clamp(Vector2D{0.0001, 0.0001}, Vector2D{1, 1});
                uvBR           = uvBR * FIX;
            }
        }
    }

    return {.topLeft = uvTL, .bottomRight = uvBR};
}
