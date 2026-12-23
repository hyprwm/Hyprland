#include "ViewListeners.hpp"

#include <algorithm>

using namespace Lifecycle;

void CViewListeners::add(PHLVIEWREF view, std::vector<CHyprSignalListener>&& listeners) {
    // views can go away without their destroy reaching us
    std::erase_if(m_entries, [](const auto& e) { return !e.view; });

    m_entries.emplace_back(SEntry{.view = std::move(view), .listeners = std::move(listeners)});
}

void CViewListeners::remove(const PHLVIEWREF& view) {
    // the listener currently emitting stays alive until it returns, the signal holds it
    std::erase_if(m_entries, [&view](const auto& e) { return e.view == view; });
}
