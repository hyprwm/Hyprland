#pragma once

#include <vector>
#include <cstdint>
#include "platform/WaylandProtocol.hpp"
#include "wayland-drm.hpp"
#include "platform/types/Buffer.hpp"
#include "platform/types/DMABuffer.hpp"

class CMesaDRMBufferResource {
  public:
    CMesaDRMBufferResource(uint32_t id, wl_client* client, const Aquamarine::SDMABUFAttrs& attrs, std::array<Hyprutils::OS::CFileDescriptor, 4> fds);
    ~CMesaDRMBufferResource();

    bool good();

  private:
    SP<CDMABuffer> m_buffer;

    struct {
        CHyprSignalListener bufferResourceDestroy;
    } m_listeners;

    friend class CMesaDRMResource;
};

class CMesaDRMResource {
  public:
    CMesaDRMResource(SP<CWlDrm> resource_);

    bool good();

  private:
    SP<CWlDrm> m_resource;
};

class CMesaDRMProtocol : public IWaylandProtocol {
  public:
    CMesaDRMProtocol(const wl_interface* iface, const int& ver, const std::string& name);

    virtual void bindManager(wl_client* client, void* data, uint32_t ver, uint32_t id);

  private:
    void destroyResource(CMesaDRMResource* resource);
    void destroyResource(CMesaDRMBufferResource* resource);

    //
    std::vector<SP<CMesaDRMResource>>       m_managers;
    std::vector<SP<CMesaDRMBufferResource>> m_buffers;

    std::string                             m_nodeName = "";

    friend class CMesaDRMResource;
    friend class CMesaDRMBufferResource;
};

namespace PROTO {
    inline UP<CMesaDRMProtocol> mesaDRM;
};
