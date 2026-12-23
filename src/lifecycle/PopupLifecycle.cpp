#include "PopupLifecycle.hpp"

#include "../desktop/view/Popup.hpp"
#include "../desktop/view/popup/PopupBackend.hpp"
#include "../event/EventBus.hpp"

using namespace Lifecycle;

UP<CPopupLifecycle>& Lifecycle::popupLifecycle() {
    static UP<CPopupLifecycle> p;
    return p;
}

CPopupLifecycle::CPopupLifecycle() {
    m_viewCreated = Event::bus()->m_events.view.create.listen([this](PHLVIEW view) {
        const auto POPUP = Desktop::View::CPopup::fromView(view);

        // head nodes have no backend, they never map
        if (!POPUP || !POPUP->m_backend)
            return;

        auto&      events = POPUP->m_backend->m_events;
        const auto REF    = WP<Desktop::View::CPopup>{POPUP};

        m_popups.add(view,
                     {
                         events.map.listen([this, REF] {
                             if (const auto POPUP = REF.lock())
                                 map(POPUP);
                         }),
                         events.unmap.listen([this, REF] {
                             if (const auto POPUP = REF.lock())
                                 unmap(POPUP);
                         }),
                         events.dismissed.listen([this, REF] {
                             if (const auto POPUP = REF.lock())
                                 unmap(POPUP);
                         }),
                         events.destroy.listen([this, REF] {
                             if (const auto POPUP = REF.lock())
                                 destroy(POPUP);
                         }),
                     });
    });
}

void CPopupLifecycle::map(SP<Desktop::View::CPopup> popup) {
    popup->onMap();
}

void CPopupLifecycle::unmap(SP<Desktop::View::CPopup> popup) {
    popup->onUnmap();
}

void CPopupLifecycle::destroy(SP<Desktop::View::CPopup> popup) {
    popup->onDestroy();
    m_popups.remove(popup);
}
