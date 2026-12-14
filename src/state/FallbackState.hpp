#pragma once

#include "../desktop/DesktopTypes.hpp"
#include "../helpers/signal/Signal.hpp"
#include "../eventLoop/EventLoopTimer.hpp"
#include "../helpers/memory/ManagerRegistry.hpp"

namespace Event {
    class CEventBus;
}

namespace State {
    constexpr const char* FALLBACK_OUTPUT_NAME = "FALLBACK";

    class CFallbackStateKeeper : public Core::Manager<Event::CEventBus> {
      public:
        CFallbackStateKeeper();
        ~CFallbackStateKeeper();

        CFallbackStateKeeper(const CFallbackStateKeeper&&) = delete;
        CFallbackStateKeeper(const CFallbackStateKeeper&)  = delete;
        CFallbackStateKeeper(CFallbackStateKeeper&)        = delete;

        PHLMONITOR fallbackOutput() const;

      private:
        void                           initSignals();
        void                           initOutput();

        void                           setFallbackActive(bool enabled);

        PHLMONITOR                     m_fallbackOutput;
        bool                           m_fallbackActive = false;

        SP<EventLoop::CEventLoopTimer> m_launchTimer;

        bool                           m_fallbackStateUpdateDeferred = false;

        struct {
            CHyprSignalListener newMon;
            CHyprSignalListener monitorRemoved;
            CHyprSignalListener monitorAdded;
            CHyprSignalListener start;
            CHyprSignalListener ready;
        } m_listeners;
    };

    UP<CFallbackStateKeeper>& fallbackState();
}