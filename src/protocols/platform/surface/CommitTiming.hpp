#pragma once

#include <vector>
#include "../WaylandProtocol.hpp"
#include "commit-timing-v1.hpp"

#include "../../../helpers/signal/Signal.hpp"
#include "../../../helpers/time/Time.hpp"

class CWLSurfaceResource;
namespace EventLoop {
    class CEventLoopTimer;
}
struct SSurfaceState;

class CCommitTimerResource {
  public:
    CCommitTimerResource(UP<CWpCommitTimerV1>&& resource_, SP<CWLSurfaceResource> surface);

    bool good();

  private:
    UP<CWpCommitTimerV1>   m_resource;
    WP<CWLSurfaceResource> m_surface;

    // states this timer has TIMER-locked and not yet released; drained by the per-present path.
    std::vector<WP<SSurfaceState>> m_pendingTimedStates;

    // release the TIMER lock on any queued state whose target is at or before the upcoming flip.
    void releaseDueStates(const Time::steady_tp& upcomingFlip);

    struct {
        CHyprSignalListener surfaceStateCommit;
    } m_listeners;

    friend class CCommitTimingProtocol;
    friend class CCommitTimingManagerResource;
};

class CCommitTimingManagerResource {
  public:
    CCommitTimingManagerResource(UP<CWpCommitTimingManagerV1>&& resource_);
    ~CCommitTimingManagerResource();

    bool good();

  private:
    UP<CWpCommitTimingManagerV1> m_resource;
};

class CCommitTimingProtocol : public IWaylandProtocol {
  public:
    CCommitTimingProtocol(const wl_interface* iface, const int& ver, const std::string& name);

    virtual void bindManager(wl_client* client, void* data, uint32_t ver, uint32_t id);

  private:
    void destroyResource(CCommitTimingManagerResource* resource);
    void destroyResource(CCommitTimerResource* resource);
    void onMonitorPresent(PHLMONITOR m, const Time::steady_tp& presentTime);
    //
    std::vector<UP<CCommitTimingManagerResource>> m_managers;
    std::vector<UP<CCommitTimerResource>>         m_timers;

    struct {
        CHyprSignalListener monitorPresented;
    } m_listeners;

    friend class CCommitTimingManagerResource;
    friend class CCommitTimerResource;
};

namespace PROTO {
    inline UP<CCommitTimingProtocol> commitTiming;
};
