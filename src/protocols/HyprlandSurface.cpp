#include "HyprlandSurface.hpp"
#include "../desktop/view/LayerSurface.hpp"
#include "../desktop/view/Subsurface.hpp"
#include "../desktop/view/WLSurface.hpp"
#include "../desktop/view/window/Window.hpp"
#include "../output/Monitor.hpp"
#include "../render/ElementRenderer.hpp"
#include "../render/Renderer.hpp"
#include "../render/transformer/Transformer.hpp"
#include "../state/MonitorState.hpp"
#include "core/Compositor.hpp"
#include "core/Subcompositor.hpp"
#include "hyprland-surface-v1.hpp"
#include <algorithm>
#include <cmath>
#include <hyprutils/math/Region.hpp>
#include <wayland-server.h>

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

CHyprlandSurface::CHyprlandSurface(SP<CHyprlandSurfaceV1> resource, SP<CWLSurfaceResource> surface) : m_surface(surface) {
    setResource(std::move(resource));
}

bool CHyprlandSurface::good() const {
    return m_resource->resource();
}

void CHyprlandSurface::setResource(SP<CHyprlandSurfaceV1> resource) {
    m_resource = std::move(resource);

    if UNLIKELY (!m_resource->resource())
        return;

    m_resource->setDestroy([this](CHyprlandSurfaceV1* resource) { destroy(); });
    m_resource->setOnDestroy([this](CHyprlandSurfaceV1* resource) { destroy(); });

    m_resource->setSetOpacity([this](CHyprlandSurfaceV1* resource, uint32_t opacity) {
        if UNLIKELY (!m_surface) {
            m_resource->error(HYPRLAND_SURFACE_V1_ERROR_NO_SURFACE, "set_opacity called for destroyed wl_surface");
            return;
        }

        auto fOpacity = wl_fixed_to_double(opacity);
        if UNLIKELY (fOpacity < 0.0 || fOpacity > 1.0) {
            m_resource->error(HYPRLAND_SURFACE_V1_ERROR_OUT_OF_RANGE, "set_opacity called with an opacity value larger than 1.0 or smaller than 0.0.");
            return;
        }

        m_opacity = fOpacity;
        markPending();
    });

    m_resource->setSetVisibleRegion([this](CHyprlandSurfaceV1* resource, wl_resource* region) {
        if (!region) {
            m_visibleRegion.clear();
            markPending();
            return;
        }

        m_visibleRegion = CWLRegionResource::fromResource(region)->m_region;
        markPending();
    });

    if (m_surface && m_surface->m_current.bufferSize.x > 0 && m_surface->m_current.bufferSize.y > 0)
        m_lastBufferSize = m_surface->m_current.bufferSize;

    m_listeners.surfaceCommitted = m_surface->m_events.commit.listen([this] {
        auto surface = Desktop::View::CWLSurface::fromResource(m_surface.lock());
        if (!surface) {
            if (!m_resource)
                PROTO::hyprlandSurface->destroySurface(this);
            return;
        }

        const auto& cur               = m_surface->m_current;
        const bool  opacityChanged    = surface->m_overallOpacity != m_opacity;
        const bool  regionChanged     = !pixman_region32_equal(surface->m_visibleRegion.pixman(), m_visibleRegion.pixman());
        const bool  hasMask           = !surface->m_visibleRegion.empty() || !m_visibleRegion.empty();
        const bool  bufferSizeChanged = m_lastBufferSize != Vector2D{} && cur.bufferSize != m_lastBufferSize;
        const bool  mappingChanged    = hasMask && (cur.updated.bits.viewport || cur.updated.bits.scale || cur.updated.bits.transform || bufferSizeChanged);

        surface->m_overallOpacity = m_opacity;
        if (cur.bufferSize.x > 0 && cur.bufferSize.y > 0)
            m_lastBufferSize = cur.bufferSize;
        else
            m_lastBufferSize = {};

        const auto box        = surface->getSurfaceBoxGlobal();
        const auto view       = surface->view();
        const auto subsurface = Desktop::View::CSubsurface::fromView(view);
        if (opacityChanged || mappingChanged) {
            surface->m_visibleRegion = m_visibleRegion;
            if (box.has_value())
                g_pHyprRenderer->damageBox(projectedSurfaceBox(subsurface, *box));
        } else if (regionChanged && box.has_value()) {
            const auto rawSurface = m_surface.lock();
            if (surface->small() || isSquishedSubsurface(subsurface, rawSurface, *box)) {
                surface->m_visibleRegion = m_visibleRegion;
                g_pHyprRenderer->damageBox(projectedSurfaceBox(subsurface, *box));
            } else if (cur.bufferSize.x > 0 && cur.bufferSize.y > 0) {
                const CBox    bufferBox{Vector2D(), cur.bufferSize};
                const CRegion prevVisibleRegion = surface->m_visibleRegion;
                const bool    oldUnrestricted   = prevVisibleRegion.empty();
                const bool    newUnrestricted   = m_visibleRegion.empty();
                const CRegion clippedOld        = oldUnrestricted ? CRegion{} : clipVisibleMask(prevVisibleRegion, bufferBox);
                const CRegion clippedNew        = newUnrestricted ? CRegion{} : clipVisibleMask(m_visibleRegion, bufferBox);

                surface->m_visibleRegion = m_visibleRegion;

                if (oldUnrestricted || newUnrestricted || !pixman_region32_equal(clippedOld.pixman(), clippedNew.pixman())) {
                    const auto pWindow = subsurface ? subsurface->windowParent() : Desktop::View::CWindow::fromView(view);
                    const auto pLS     = Desktop::View::CLayerSurface::fromView(view);
                    const bool main    = !subsurface && pWindow != nullptr;

                    for (auto const& m : State::monitorState()->monitors()) {
                        if (m->isMirror())
                            continue;

                        const CBox localBox = box->copy().translate(-m->m_position);
                        const CBox projBox  = localBox.copy().scale(m->m_scale).round();
                        if (projBox.w <= 0 || projBox.h <= 0)
                            continue;

                        const bool     misalignedFSV1 = Render::isMisalignedFSV1(pWindow, pLS, rawSurface, m, projBox.size());
                        const auto     uv             = Render::calculateSurfaceUV(pWindow, rawSurface, m, main, projBox.size(), misalignedFSV1);
                        const auto     uvExtent       = uv.bottomRight - uv.topLeft;
                        const Vector2D uvMin          = uv.topLeft * cur.bufferSize;
                        const Vector2D uvMax          = uv.bottomRight * cur.bufferSize;
                        const bool     validUV        = uvExtent.x > 0.0 && uvExtent.y > 0.0 && std::isfinite(uvMin.x) && std::isfinite(uvMin.y) && std::isfinite(uvMax.x) &&
                            std::isfinite(uvMax.y) && std::abs(uvMin.x) < 1e8 && std::abs(uvMin.y) < 1e8 && std::abs(uvMax.x) < 1e8 && std::abs(uvMax.y) < 1e8;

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
                            g_pHyprRenderer->damageRegionDiff(oldRegion, newRegion, *box, scale, CBox{{}, projLogicalSize}, m);
                        } else {
                            const CBox fullDamage = Render::pixelBoxForLogical(localBox, m->m_scale);
                            if (!fullDamage.empty())
                                m->addDamage(fullDamage);
                        }
                    }
                }
            } else
                surface->m_visibleRegion = m_visibleRegion;
        } else
            surface->m_visibleRegion = m_visibleRegion;

        if (!m_resource)
            PROTO::hyprlandSurface->destroySurface(this);
    });

    m_listeners.surfaceDestroyed = m_surface->m_events.destroy.listen([this] {
        if (!m_resource)
            PROTO::hyprlandSurface->destroySurface(this);
    });
}

void CHyprlandSurface::destroy() {
    m_resource.reset();
    m_opacity        = 1.F;
    m_lastBufferSize = {};

    m_visibleRegion.clear();
    markPending();

    if (!m_surface)
        PROTO::hyprlandSurface->destroySurface(this);
}

void CHyprlandSurface::markPending() {
    if (m_surface)
        m_surface->m_pending.updated.bits.hyprlandSurface = true;
}

CHyprlandSurfaceProtocol::CHyprlandSurfaceProtocol(const wl_interface* iface, const int& ver, const std::string& name) : IWaylandProtocol(iface, ver, name) {
    ;
}

void CHyprlandSurfaceProtocol::bindManager(wl_client* client, void* data, uint32_t ver, uint32_t id) {
    auto manager = m_managers.emplace_back(makeUnique<CHyprlandSurfaceManagerV1>(client, ver, id)).get();
    manager->setOnDestroy([this](CHyprlandSurfaceManagerV1* manager) { destroyManager(manager); });

    manager->setDestroy([this](CHyprlandSurfaceManagerV1* manager) { destroyManager(manager); });
    manager->setGetHyprlandSurface(
        [this](CHyprlandSurfaceManagerV1* manager, uint32_t id, wl_resource* surface) { getSurface(manager, id, CWLSurfaceResource::fromResource(surface)); });
}

void CHyprlandSurfaceProtocol::destroyManager(CHyprlandSurfaceManagerV1* manager) {
    std::erase_if(m_managers, [&](const auto& p) { return p.get() == manager; });
}

void CHyprlandSurfaceProtocol::destroySurface(CHyprlandSurface* surface) {
    std::erase_if(m_surfaces, [&](const auto& entry) { return entry.second.get() == surface; });
}

void CHyprlandSurfaceProtocol::getSurface(CHyprlandSurfaceManagerV1* manager, uint32_t id, SP<CWLSurfaceResource> surface) {
    CHyprlandSurface* hyprlandSurface = nullptr;
    auto              iter            = std::ranges::find_if(m_surfaces, [&](const auto& entry) { return entry.second->m_surface == surface; });

    if (iter != m_surfaces.end()) {
        if (iter->second->m_resource) {
            LOG(Log::ERR, "HyprlandSurface already present for surface {:x}", (uintptr_t)surface.get());
            manager->error(HYPRLAND_SURFACE_MANAGER_V1_ERROR_ALREADY_CONSTRUCTED, "HyprlandSurface already present");
            return;
        } else {
            iter->second->setResource(makeShared<CHyprlandSurfaceV1>(manager->client(), manager->version(), id));
            hyprlandSurface = iter->second.get();
        }
    } else {
        hyprlandSurface =
            m_surfaces.emplace(surface, makeUnique<CHyprlandSurface>(makeShared<CHyprlandSurfaceV1>(manager->client(), manager->version(), id), surface)).first->second.get();
    }

    if UNLIKELY (!hyprlandSurface->good()) {
        manager->noMemory();
        m_surfaces.erase(surface);
    }
}
