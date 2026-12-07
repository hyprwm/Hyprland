#include "BackgroundEffect.hpp"
#include "../config/ConfigValue.hpp"
#include "../desktop/view/WLSurface.hpp"
#include "../desktop/view/window/Window.hpp"
#include "../desktop/view/window/WindowEffectsController.hpp"
#include "../render/Renderer.hpp"
#include "core/Compositor.hpp"
#include "ext-background-effect-v1.hpp"
#include <wayland-server.h>

CBackgroundEffect::CBackgroundEffect(SP<CExtBackgroundEffectSurfaceV1> resource, SP<CWLSurfaceResource> surface) : m_surface(surface) {
    setResource(std::move(resource));
}

bool CBackgroundEffect::good() const {
    return m_resource->resource();
}

void CBackgroundEffect::setResource(SP<CExtBackgroundEffectSurfaceV1> resource) {
    m_resource = std::move(resource);

    if UNLIKELY (!m_resource->resource())
        return;

    m_resource->setDestroy([this](CExtBackgroundEffectSurfaceV1* resource) { destroy(); });
    m_resource->setOnDestroy([this](CExtBackgroundEffectSurfaceV1* resource) { destroy(); });

    m_resource->setSetBlurRegion([this](CExtBackgroundEffectSurfaceV1* resource, wl_resource* region) {
        if UNLIKELY (!m_surface) {
            m_resource->error(EXT_BACKGROUND_EFFECT_SURFACE_V1_ERROR_SURFACE_DESTROYED, "set_blur_region called for destroyed wl_surface");
            return;
        }

        if (!region) {
            m_blurRegion.clear();
            markPending();
            return;
        }

        m_blurRegion = CWLRegionResource::fromResource(region)->m_region;
        markPending();
    });

    m_listeners.surfaceCommitted = m_surface->m_events.commit.listen([this] {
        auto hlSurface = Desktop::View::CWLSurface::fromResource(m_surface.lock());

        if (!hlSurface) {
            if (!m_resource)
                PROTO::backgroundEffect->destroyEffect(this);
            return;
        }

        if (!m_resource) {
            // effect was destroyed, clear state on commit per spec
            if (hlSurface->m_hasBackgroundEffect) {
                hlSurface->m_hasBackgroundEffect = false;
                hlSurface->m_blurRegion.clear();
                if (const auto box = hlSurface->getSurfaceBoxGlobal(); box.has_value()) {
                    const auto pWindow     = Desktop::View::CWindow::fromView(hlSurface->view());
                    const CBox targetBox   = pWindow && pWindow->effects().hasActiveTransformers() ? pWindow->effects().transformBoxForDamage(*box) : *box;
                    g_pHyprRenderer->damageBox(targetBox);
                }
            }
            PROTO::backgroundEffect->destroyEffect(this);
            return;
        }

        static auto PSHADERBLURBLEND = CConfigValue<Config::BOOL>("render:use_shader_blur_blend");

        if (const auto box = hlSurface->getSurfaceBoxGlobal(); box.has_value()) {
            const auto pWindow      = Desktop::View::CWindow::fromView(hlSurface->view());
            const bool transformed  = pWindow && pWindow->effects().hasActiveTransformers();
            const bool emptyToggled = hlSurface->m_blurRegion.empty() != m_blurRegion.empty();
            if (transformed) {
                if (!hlSurface->m_hasBackgroundEffect || emptyToggled)
                    g_pHyprRenderer->damageBox(pWindow->effects().transformBoxForDamage(*box));
            } else {
                const bool wholeSurfaceBlur    = *PSHADERBLURBLEND || (hlSurface->small() && !hlSurface->m_fillIgnoreSmall);
                const bool blurChangesWholeBox = wholeSurfaceBlur && emptyToggled;

                if (!hlSurface->m_hasBackgroundEffect || blurChangesWholeBox)
                    g_pHyprRenderer->damageBox(*box);
                else
                    g_pHyprRenderer->damageRegionDiff(hlSurface->m_blurRegion, m_blurRegion, *box);
            }
        }

        hlSurface->m_hasBackgroundEffect = true;
        hlSurface->m_blurRegion          = m_blurRegion;
    });

    m_listeners.surfaceDestroyed = m_surface->m_events.destroy.listen([this] {
        if (!m_resource)
            PROTO::backgroundEffect->destroyEffect(this);
    });
}

void CBackgroundEffect::markPending() {
    if (m_surface)
        m_surface->m_pending.updated.bits.backgroundEffect = true;
}

void CBackgroundEffect::destroy() {
    m_resource.reset();
    m_blurRegion.clear();
    markPending();
    // The spec requires effect removal to be double-buffered: state is cleared on next wl_surface commit.
    // If the surface is already destroyed, clean up immediately.
    if (!m_surface)
        PROTO::backgroundEffect->destroyEffect(this);
}

CBackgroundEffectProtocol::CBackgroundEffectProtocol(const wl_interface* iface, const int& ver, const std::string& name) : IWaylandProtocol(iface, ver, name) {
    ;
}

void CBackgroundEffectProtocol::bindManager(wl_client* client, void* data, uint32_t ver, uint32_t id) {
    auto manager = m_managers.emplace_back(makeUnique<CExtBackgroundEffectManagerV1>(client, ver, id)).get();
    manager->setOnDestroy([this](CExtBackgroundEffectManagerV1* manager) { destroyManager(manager); });
    manager->setDestroy([this](CExtBackgroundEffectManagerV1* manager) { destroyManager(manager); });

    manager->sendCapabilities(EXT_BACKGROUND_EFFECT_MANAGER_V1_CAPABILITY_BLUR);

    manager->setGetBackgroundEffect(
        [this](CExtBackgroundEffectManagerV1* manager, uint32_t id, wl_resource* surface) { getBackgroundEffect(manager, id, CWLSurfaceResource::fromResource(surface)); });
}

void CBackgroundEffectProtocol::destroyManager(CExtBackgroundEffectManagerV1* manager) {
    std::erase_if(m_managers, [&](const auto& p) { return p.get() == manager; });
}

void CBackgroundEffectProtocol::destroyEffect(CBackgroundEffect* effect) {
    std::erase_if(m_effects, [&](const auto& entry) { return entry.second.get() == effect; });
}

void CBackgroundEffectProtocol::getBackgroundEffect(CExtBackgroundEffectManagerV1* manager, uint32_t id, SP<CWLSurfaceResource> surface) {
    CBackgroundEffect* effect = nullptr;
    auto               iter   = std::ranges::find_if(m_effects, [&](const auto& entry) { return entry.second->m_surface == surface; });

    if (iter != m_effects.end()) {
        if (iter->second->m_resource) {
            LOG(Log::ERR, "BackgroundEffect already present for surface {:x}", (uintptr_t)surface.get());
            manager->error(EXT_BACKGROUND_EFFECT_MANAGER_V1_ERROR_BACKGROUND_EFFECT_EXISTS, "BackgroundEffect already present");
            return;
        } else {
            iter->second->setResource(makeShared<CExtBackgroundEffectSurfaceV1>(manager->client(), manager->version(), id));
            effect = iter->second.get();
        }
    } else {
        effect = m_effects.emplace(surface, makeUnique<CBackgroundEffect>(makeShared<CExtBackgroundEffectSurfaceV1>(manager->client(), manager->version(), id), surface))
                     .first->second.get();
    }

    if UNLIKELY (!effect->good()) {
        manager->noMemory();
        m_effects.erase(surface);
        return;
    }

    effect->markPending();
}
