#pragma once

#include <string>

#include "../../helpers/memory/Memory.hpp"
#include "../../helpers/memory/ManagerRegistry.hpp"
#include "../../helpers/signal/Signal.hpp"

namespace Event {
    class CEventBus;
}

namespace IPC::Socket2 {
    struct SEvent {
        std::string event;
        std::string data;
    };

    class IImplementation;
    class CEventForwarder;

    class CSocket2 : public Core::Manager<Event::CEventBus> {
      public:
        CSocket2();
        ~CSocket2() = default;

        void postEvent(SEvent&& event);

      private:
        UP<IImplementation> m_impl;
        UP<CEventForwarder> m_forwarder;
    };

    UP<CSocket2>& sock();
};