#pragma once

#include <condition_variable>
#include <map>
#include <mutex>
#include <thread>
#include <wayland-server.h>
#include "../helpers/signal/Signal.hpp"
#include <hyprutils/os/FileDescriptor.hpp>

#include "EventLoopTimer.hpp"
#include "../helpers/memory/ManagerRegistry.hpp"

namespace Aquamarine {
    struct SPollFD;
};

class CAsyncDialogBox;
class CMainLoopExecutor;

namespace EventLoop {
    struct SEventLoopDoLaterLock {
        SEventLoopDoLaterLock(uint64_t seq);
        ~SEventLoopDoLaterLock();

        uint64_t seq = 0;
    };

    struct SReadableWaiter {
        wl_event_source*               source;
        Hyprutils::OS::CFileDescriptor fd;
        std::function<void()>          fn;

        SReadableWaiter(wl_event_source* src, Hyprutils::OS::CFileDescriptor f, std::function<void()> func) : source(src), fd(std::move(f)), fn(std::move(func)) {}

        ~SReadableWaiter() {
            if (source) {
                wl_event_source_remove(source);
                source = nullptr;
            }
        }

        // copy
        SReadableWaiter(const SReadableWaiter&)            = delete;
        SReadableWaiter& operator=(const SReadableWaiter&) = delete;

        // move
        SReadableWaiter(SReadableWaiter&& other) noexcept            = default;
        SReadableWaiter& operator=(SReadableWaiter&& other) noexcept = default;
    };

    class CEventLoopManager : public Core::Manager<> {
      public:
        CEventLoopManager(wl_display* display, wl_event_loop* wlEventLoop);
        ~CEventLoopManager();

        void enterLoop();

        // Note: timers are held weakly. Keep the SP alive for as long as the timer should fire.
        void addTimer(SP<CEventLoopTimer> timer);
        void removeTimer(SP<CEventLoopTimer> timer);

        void onTimerFire();

        // schedules a recalc of the timers
        void scheduleRecalc();

        // schedules a function to run later, aka in a wayland idle event. Returns a sequence which can be used to remove it.
        uint64_t doLater(const std::function<void()>& fn);
        void     removeDoLater(uint64_t seq);

        // automatically cleaned up doLater instance
        [[nodiscard]] UP<SEventLoopDoLaterLock> doLaterLock(const std::function<void()>& fn);

        struct SIdleData {
            wl_event_source*                                        eventSource = nullptr;
            std::vector<std::pair<uint64_t, std::function<void()>>> fns;
            decltype(fns)                                           spareFns;
            decltype(fns)*                                          running = nullptr;
        };

        WP<SReadableWaiter> doOnReadable(Hyprutils::OS::CFileDescriptor fd, std::function<void()>&& fn);
        void                removeReadableWaiter(const WP<SReadableWaiter>& waiter);
        void                onFdReadable(SReadableWaiter* waiter);
        void                onFdReadableFail(SReadableWaiter* waiter);

      private:
        // Manages the event sources after AQ pollFDs change.
        void syncPollFDs();
        void nudgeTimers();

        struct SEventSourceData {
            SP<Aquamarine::SPollFD> pollFD;
            wl_event_source*        eventSource = nullptr;
        };

        struct {
            wl_event_loop*   loop        = nullptr;
            wl_display*      display     = nullptr;
            wl_event_source* eventSource = nullptr;
        } m_wayland;

        struct {
            std::vector<WP<CEventLoopTimer>> timers;
            Hyprutils::OS::CFileDescriptor   timerfd;
            bool                             recalcScheduled = false;
        } m_timers;

        SIdleData                        m_idle;
        std::map<int, SEventSourceData>  m_aqEventSources;
        std::vector<UP<SReadableWaiter>> m_readableWaiters;

        struct {
            CHyprSignalListener pollFDsChanged;
        } m_listeners;

        wl_event_source* m_configWatcherInotifySource = nullptr;

        friend class ::CAsyncDialogBox;
        friend class ::CMainLoopExecutor;
    };

    UP<CEventLoopManager>& mgr();
}
