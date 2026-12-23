#pragma once

#include <vector>
#include <cstdint>
#include "../WaylandProtocol.hpp"
#include "wayland.hpp"
#include "../../../helpers/signal/Signal.hpp"
#include "../../../helpers/math/Math.hpp"
#include "../../../helpers/cm/ColorManagement.hpp"

class CWLOutputProtocol;
class CWLSurfaceResource;

class CWLOutputResource {
  public:
    CWLOutputResource(SP<CWlOutput> resource_, PHLMONITOR pMonitor, WP<CWLOutputProtocol> owner);
    static SP<CWLOutputResource> fromResource(wl_resource*);

    bool                         good();
    wl_client*                   client();
    SP<CWlOutput>                getResource();
    void                         updateState();

    // the current image description of the output's monitor
    NColorManagement::PImageDescription imageDescription() const;

    PHLMONITORREF                       m_monitor;
    WP<CWLOutputProtocol>               m_owner;
    WP<CWLOutputResource>               m_self;

  private:
    SP<CWlOutput> m_resource;
    wl_client*    m_client = nullptr;

    friend class CWLOutputProtocol;
};

class CWLOutputProtocol : public IWaylandProtocol {
  public:
    CWLOutputProtocol(const wl_interface* iface, const int& ver, const std::string& name, PHLMONITOR pMonitor);

    // the current global of the monitor, if there is one
    static SP<CWLOutputProtocol> forMonitor(PHLMONITOR monitor);

    const std::string&           name() const;

    // what surface protocols need to know about the output
    bool                                hasMonitor() const;
    bool                                active() const;
    bool                                tearing() const;
    CBox                                logicalBox() const;
    float                               refreshRate() const;
    bool                                isScanoutSurface(SP<CWLSurfaceResource> surface) const;
    NColorManagement::PImageDescription preferredImageDescriptionFor(SP<CWLSurfaceResource> surface) const;

    virtual void                        bindManager(wl_client* client, void* data, uint32_t ver, uint32_t id);

    std::vector<SP<CWLOutputResource>>  outputResourcesFrom(wl_client* client);
    void                                sendDone();

    PHLMONITORREF                       m_monitor;
    WP<CWLOutputProtocol>               m_self;

    // will mark the protocol for removal, will be removed when no. of bound outputs is 0 (or when overwritten by a new global)
    void remove();
    bool isDefunct();         // true if above was called
    bool hasBoundResources(); // true if any client still holds a wl_output resource of ours

    struct {
        CSignalT<SP<CWLOutputResource>> outputBound;
    } m_events;

  private:
    void destroyResource(CWLOutputResource* resource);

    //
    std::vector<SP<CWLOutputResource>> m_outputs;
    bool                               m_defunct = false;
    std::string                        m_name    = "";

    struct {
        CHyprSignalListener modeChanged;
    } m_listeners;

    friend class CWLOutputResource;
};

namespace PROTO {
    inline std::unordered_map<std::string, SP<CWLOutputProtocol>> outputs;
    // defunct globals that are gone but not yet unref'd by all clients. Destroying their
    // still-bound resources server-side would fatally error the clients ("invalid object"
    // on their in-flight wl_output.release); they are kept here until every client has
    // released, then drop out via destroyResource.
    inline std::vector<SP<CWLOutputProtocol>> defunctOutputs;
};
