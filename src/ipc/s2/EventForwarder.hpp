#pragma once

#include <vector>

#include "../../helpers/signal/Signal.hpp"

namespace IPC::Socket2 {
    class CSocket2;

    // Posts events from the event bus to socket2 clients.
    class CEventForwarder {
      public:
        CEventForwarder(CSocket2& socket);

      private:
        CSocket2&                        m_socket;
        std::vector<CHyprSignalListener> m_listeners;
    };
}
