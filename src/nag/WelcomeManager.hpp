#pragma once

#include "../helpers/memory/Memory.hpp"

namespace Nag {
    class CWelcomeManager {
      public:
        CWelcomeManager();

        // whether the welcome screen was shown this boot.
        bool fired();

      private:
        bool m_fired = false;
    };

    UP<CWelcomeManager>& welcome();
}
