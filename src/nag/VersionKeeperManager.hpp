#pragma once

#include "../helpers/memory/Memory.hpp"

namespace Nag {
    class CVersionKeeperManager {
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
