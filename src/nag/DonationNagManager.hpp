#pragma once

#include "../helpers/memory/Memory.hpp"
#include "../helpers/memory/ManagerRegistry.hpp"

namespace Config {
    class IConfigManager;
}
namespace Nag {
    class CVersionKeeperManager;
}
namespace EventLoop {
    class CEventLoopManager;
}

namespace Nag {
    class CDonationNagManager : public Core::Manager<Config::IConfigManager, Nag::CVersionKeeperManager, EventLoop::CEventLoopManager> {
      public:
        CDonationNagManager();

        // whether the donation nag was shown this boot.
        bool fired();

      private:
        struct SStateData {
            uint64_t epoch = 0;
            uint64_t major = 0;
        };

        SStateData getState();
        void       writeState(const SStateData& s);
        void       fire();

        bool       m_fired = false;
    };

    UP<CDonationNagManager>& donation();
}
