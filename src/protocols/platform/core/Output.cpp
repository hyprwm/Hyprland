#include "Output.hpp"
#include "Compositor.hpp"
#include "../../../output/Monitor.hpp"
#include "../../../output/MonitorScanoutController.hpp"
#include "../../../desktop/view/WLSurface.hpp"

CWLOutputResource::CWLOutputResource(SP<CWlOutput> resource_, PHLMONITOR pMonitor, WP<CWLOutputProtocol> owner) : m_monitor(pMonitor), m_owner(owner), m_resource(resource_) {
    if UNLIKELY (!good())
        return;

    m_resource->setData(this);

    m_client = m_resource->client();

    // route through the owning protocol object, not a name lookup: after a monitor
    // unplug/replug PROTO::outputs.at(name) is a *new* global, and releases meant for the
    // old defunct one would never drain it.
    m_resource->setOnDestroy([this](CWlOutput* r) {
        if (m_owner)
            m_owner->destroyResource(this);
    });
    m_resource->setRelease([this](CWlOutput* r) {
        if (m_owner)
            m_owner->destroyResource(this);
    });

    if (!m_monitor || !m_monitor->m_output || !m_owner || m_owner->m_defunct)
        return;

    if (m_resource->version() >= 4) {
        m_resource->sendName(m_monitor->m_name.c_str());
        m_resource->sendDescription(m_monitor->m_description.c_str());
    }

    updateState();

    const auto PMONITOR = m_monitor.lock();
    if (!PMONITOR)
        return;

    PROTO::compositor->forEachSurface([PMONITOR](SP<CWLSurfaceResource> surf) {
        auto HLSurf = Desktop::View::CWLSurface::fromResource(surf);

        if (!HLSurf)
            return;

        const auto GEOMETRY = HLSurf->getSurfaceBoxGlobal();

        if (!GEOMETRY.has_value())
            return;

        if (!PMONITOR->logicalBox().expand(-4).overlaps(*GEOMETRY))
            return;

        surf->enter(PMONITOR);
    });
}

SP<CWLOutputResource> CWLOutputResource::fromResource(wl_resource* res) {
    auto data = sc<CWLOutputResource*>(sc<CWlOutput*>(wl_resource_get_user_data(res))->data());
    return data ? data->m_self.lock() : nullptr;
}

bool CWLOutputResource::good() {
    return m_resource->resource();
}

wl_client* CWLOutputResource::client() {
    return m_client;
}

SP<CWlOutput> CWLOutputResource::getResource() {
    return m_resource;
}

void CWLOutputResource::updateState() {
    if (!m_monitor || !m_monitor->m_output || !m_owner || m_owner->m_defunct)
        return;

    if (m_resource->version() >= 2)
        m_resource->sendScale(std::ceil(m_monitor->m_scale));

    m_resource->sendMode(WL_OUTPUT_MODE_CURRENT, m_monitor->m_pixelSize.x, m_monitor->m_pixelSize.y, m_monitor->m_refreshRate * 1000.0);

    m_resource->sendGeometry(m_monitor->m_position.x, m_monitor->m_position.y, m_monitor->m_output->physicalSize.x, m_monitor->m_output->physicalSize.y,
                             m_monitor->m_output->subpixel, m_monitor->m_output->make.c_str(), m_monitor->m_output->model.c_str(), m_monitor->m_transform);

    if (m_resource->version() >= 2)
        m_resource->sendDone();
}

NColorManagement::PImageDescription CWLOutputResource::imageDescription() const {
    return m_monitor ? m_monitor->m_imageDescription : NColorManagement::PImageDescription{};
}

CWLOutputProtocol::CWLOutputProtocol(const wl_interface* iface, const int& ver, const std::string& name, PHLMONITOR pMonitor) :
    IWaylandProtocol(iface, ver, name), m_monitor(pMonitor), m_name(pMonitor->m_name) {

    m_listeners.modeChanged = m_monitor->m_events.modeChanged.listen([this] {
        for (auto const& o : m_outputs) {
            o->updateState();
        }
    });
}

SP<CWLOutputProtocol> CWLOutputProtocol::forMonitor(PHLMONITOR monitor) {
    if (!monitor)
        return nullptr;

    const auto IT = PROTO::outputs.find(monitor->m_name);
    return IT == PROTO::outputs.end() ? nullptr : IT->second;
}

const std::string& CWLOutputProtocol::name() const {
    return m_name;
}

bool CWLOutputProtocol::hasMonitor() const {
    return !!m_monitor;
}

bool CWLOutputProtocol::active() const {
    return !m_defunct && m_monitor && m_monitor->m_enabled;
}

bool CWLOutputProtocol::tearing() const {
    return m_monitor && m_monitor->scanout().activelyTearing();
}

CBox CWLOutputProtocol::logicalBox() const {
    return m_monitor ? CBox{m_monitor->m_position, m_monitor->m_size} : CBox{};
}

float CWLOutputProtocol::refreshRate() const {
    return m_monitor ? m_monitor->m_refreshRate : 0.F;
}

bool CWLOutputProtocol::isScanoutSurface(SP<CWLSurfaceResource> surface) const {
    return m_monitor && surface && m_monitor->scanout().scanoutSurface() == surface;
}

NColorManagement::PImageDescription CWLOutputProtocol::preferredImageDescriptionFor(SP<CWLSurfaceResource> surface) const {
    if (!m_monitor)
        return {};

    // auto HDR only switches once a fullscreen client submits HDR content, so offer it the description it would switch to
    return m_monitor->getAutoHDRImageDescription(surface).value_or(m_monitor->m_imageDescription);
}

void CWLOutputProtocol::bindManager(wl_client* client, void* data, uint32_t ver, uint32_t id) {
    const auto RESOURCE = m_outputs.emplace_back(makeShared<CWLOutputResource>(makeShared<CWlOutput>(client, ver, id), m_monitor.lock(), m_self));

    if UNLIKELY (!RESOURCE->good()) {
        wl_client_post_no_memory(client);
        m_outputs.pop_back();
        return;
    }

    RESOURCE->m_self = RESOURCE;

    if (m_defunct || !m_monitor || !m_monitor->m_output)
        return;

    m_events.outputBound.emit(RESOURCE);
}

void CWLOutputProtocol::destroyResource(CWLOutputResource* resource) {
    std::erase_if(m_outputs, [&](const auto& other) { return other.get() == resource; });

    if (m_outputs.empty() && m_defunct) {
        // only erase the map entry if it is actually us: a new global with the same name may
        // have replaced us (monitor replug), in which case we live in defunctOutputs.
        // NOTE: either erase drops the last ref to `this` — nothing may run after it.
        if (PROTO::outputs.contains(m_name) && PROTO::outputs.at(m_name).get() == this)
            PROTO::outputs.erase(m_name);
        else
            std::erase_if(PROTO::defunctOutputs, [this](const auto& other) { return other.get() == this; });
    }
}

bool CWLOutputProtocol::hasBoundResources() {
    return !m_outputs.empty();
}

std::vector<SP<CWLOutputResource>> CWLOutputProtocol::outputResourcesFrom(wl_client* client) {
    std::vector<SP<CWLOutputResource>> ret;

    for (auto const& r : m_outputs) {
        if (r->client() != client)
            continue;

        ret.emplace_back(r);
    }

    return ret;
}

void CWLOutputProtocol::remove() {
    if UNLIKELY (m_defunct)
        return;

    m_defunct = true;
    removeGlobal();
}

bool CWLOutputProtocol::isDefunct() {
    return m_defunct;
}

void CWLOutputProtocol::sendDone() {
    if UNLIKELY (m_defunct)
        return;

    for (auto const& r : m_outputs) {
        r->m_resource->sendDone();
    }
}
