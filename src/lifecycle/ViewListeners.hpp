#pragma once

#include <vector>

#include "../helpers/signal/Signal.hpp"
#include "../desktop/DesktopTypes.hpp"

namespace Lifecycle {
    // The listeners a lifecycle holds for each view it follows.
    class CViewListeners {
      public:
        void add(PHLVIEWREF view, std::vector<CHyprSignalListener>&& listeners);
        void remove(const PHLVIEWREF& view);

      private:
        struct SEntry {
            PHLVIEWREF                       view;
            std::vector<CHyprSignalListener> listeners;
        };

        std::vector<SEntry> m_entries;
    };
}
