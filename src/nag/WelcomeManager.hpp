#pragma once

#include "../helpers/memory/Memory.hpp"
#include "../helpers/memory/ManagerRegistry.hpp"

namespace Config {
    class IConfigManager;
}

namespace Nag {
    class CWelcomeManager : public Core::Manager<Config::IConfigManager> {
      public:
        CWelcomeManager();

        // whether the welcome screen was shown this boot.
        bool fired();

      private:
        bool m_fired = false;
    };

    UP<CWelcomeManager>& welcome();
}
