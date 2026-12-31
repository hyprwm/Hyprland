#pragma once

#include <string>

#include "../../helpers/memory/Memory.hpp"
#include "../../helpers/memory/ManagerRegistry.hpp"
#include "../../helpers/signal/Signal.hpp"

namespace IPC::Socket2 {
    struct SEvent {
        std::string event;
        std::string data;
    };

    class IImplementation;

    class CSocket2 : public Core::Manager<> {
      public:
        CSocket2();
        ~CSocket2() = default;

        void postEvent(SEvent&& event);

      private:
        UP<IImplementation> m_impl;
        CHyprSignalListener m_submapListener;
    };

    UP<CSocket2>& sock();
};