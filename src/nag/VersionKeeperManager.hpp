#pragma once

#include "../helpers/memory/Memory.hpp"
#include "../helpers/memory/ManagerRegistry.hpp"

namespace Config {
    class IConfigManager;
}
namespace EventLoop {
    class CEventLoopManager;
}

namespace Nag {
    class CVersionKeeperManager : public Core::Manager<Config::IConfigManager, EventLoop::CEventLoopManager> {
      public:
        CVersionKeeperManager();

        // whether the update screen was shown this boot.
        bool fired();

      private:
        bool isMajorVersionOlderThanRunning(const std::string& ver);

        bool m_fired = false;
    };

    UP<CVersionKeeperManager>& versionKeeper();
}
