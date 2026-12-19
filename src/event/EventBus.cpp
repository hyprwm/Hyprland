#include "EventBus.hpp"
#include <expected>

using namespace Event;

std::expected<void, std::string> CEventBus::addPluginEvent(SP<CCustomEvent> event) {
    if (!m_events.plugin.try_emplace(event->m_name, event).second) {
        return std::unexpected(std::format("failed to register event {}: event already registered.", event->m_name));
    }

    m_events.pluginEventAdded.emit(event);

    return {};
}

std::expected<void, std::string> CEventBus::removePluginEvent(const std::string& name) {
    if (!m_events.plugin.erase(name)) {
        return std::unexpected(std::format("failed to unregister event {}: event not registered.", name));
    }

    m_events.pluginEventRemoved.emit(name);

    return {};
}

UP<CEventBus>& Event::bus() {
    static UP<CEventBus> p;
    return p;
}
