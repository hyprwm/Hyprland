#include "SeatManager.hpp"
#include "../protocols/core/Seat.hpp"
#include "../protocols/core/DataDevice.hpp"
#include "../protocols/DataDeviceWlr.hpp"
#include "../protocols/ExtDataDevice.hpp"
#include "../protocols/PrimarySelection.hpp"
#include "../protocols/core/Compositor.hpp"
#include "../protocols/LayerShell.hpp"
#include "../protocols/InputCapture.hpp"
#include "../Compositor.hpp"
#include "../desktop/state/FocusState.hpp"
#include "../devices/IKeyboard.hpp"
#include "../desktop/view/LayerSurface.hpp"
#include "../input/InputManager.hpp"
#include "../state/MonitorState.hpp"
#include "devices/IHID.hpp"
#include "sessionLock/SessionLockManager.hpp"
#include "wlr-layer-shell-unstable-v1.hpp"
#include "../desktop/view/window/Window.hpp"
#include <algorithm>
#include <hyprutils/utils/ScopeGuard.hpp>
#include <ranges>

using namespace Hyprutils::Utils;
using namespace Seat;

UP<CSeatManager>& Seat::mgr() {
    static UP<CSeatManager> p;
    return p;
}

static bool surfaceInTree(SP<CWLSurfaceResource> root, SP<CWLSurfaceResource> surface) {
    if (!root || !surface)
        return false;

    if (root == surface)
        return true;

    return !!root->findFirstPreorder([surface](SP<CWLSurfaceResource> candidate) { return candidate == surface; });
}

void CKeyboardEventHandlerStack::push(WP<IKeyboardEventHandler> handler) {
    if (handler.expired())
        return;

    std::erase_if(m_handlers, [&handler](const auto& candidate) { return candidate.expired() || candidate == handler; });
    m_handlers.emplace_back(std::move(handler));
}

bool CKeyboardEventHandlerStack::remove(WP<IKeyboardEventHandler> handler) {
    bool removed = false;
    std::erase_if(m_handlers, [&handler, &removed](const auto& candidate) {
        if (candidate == handler)
            removed = true;
        return candidate.expired() || candidate == handler;
    });
    return removed;
}

bool CKeyboardEventHandlerStack::dispatch(const IKeyboard::SKeyEvent& event, SP<IKeyboard> keyboard, bool allowNewPress) {
    const auto OWNED = std::ranges::find_if(m_ownedKeys, [&event, &keyboard](const auto& key) { return key.keyboard == keyboard && key.keycode == event.keycode; });

    if (OWNED != m_ownedKeys.end()) {
        const auto HANDLER = OWNED->handler;
        if (event.state == WL_KEYBOARD_KEY_STATE_RELEASED)
            m_ownedKeys.erase(OWNED);

        if (!HANDLER.expired())
            HANDLER->onKeyboardKey(event, keyboard);
        return true;
    }

    if (!allowNewPress || event.state != WL_KEYBOARD_KEY_STATE_PRESSED)
        return false;

    pruneHandlers();
    if (m_handlers.empty())
        return false;

    const auto HANDLER = m_handlers.back();
    m_ownedKeys.emplace_back(SOwnedKey{
        .keyboard = keyboard,
        .keycode  = event.keycode,
        .handler  = HANDLER,
    });
    HANDLER->onKeyboardKey(event, keyboard);
    return true;
}

void CKeyboardEventHandlerStack::onKeyboardRemoved(SP<IKeyboard> keyboard) {
    std::erase_if(m_ownedKeys, [&keyboard](const auto& key) { return key.keyboard.expired() || key.keyboard == keyboard; });
}

void CKeyboardEventHandlerStack::pruneHandlers() {
    std::erase_if(m_handlers, [](const auto& handler) { return handler.expired(); });
}

CSeatManager::CSeatManager() {
    m_listeners.newSeatResource = PROTO::seat->m_events.newSeatResource.listen([this](const auto& resource) { onNewSeatResource(resource); });
}

CSeatManager::SSeatResourceContainer::SSeatResourceContainer(SP<CWLSeatResource> res) : resource(res) {
    listeners.destroy =
        res->m_events.destroy.listen([this] { std::erase_if(Seat::mgr()->m_seatResources, [this](const auto& e) { return e->resource.expired() || e->resource == resource; }); });
}

void CSeatManager::onNewSeatResource(SP<CWLSeatResource> resource) {
    m_seatResources.emplace_back(makeShared<SSeatResourceContainer>(resource));
}

SP<CSeatManager::SSeatResourceContainer> CSeatManager::containerForResource(SP<CWLSeatResource> seatResource) {
    for (auto const& c : m_seatResources) {
        if (c->resource == seatResource)
            return c;
    }

    return nullptr;
}

uint32_t CSeatManager::nextSerial(SP<CWLSeatResource> seatResource, bool enter) {
    if (!seatResource)
        return 0;

    auto container = containerForResource(seatResource);

    ASSERT(container);

    auto serial = wl_display_next_serial(Core::compositor()->m_wlDisplay);

    if (enter)
        container->enterSerial = serial;
    else {
        container->serials.emplace_back(serial);

        if (container->serials.size() > MAX_SERIAL_STORE_LEN)
            container->serials.erase(container->serials.begin());
    }

    return serial;
}

bool CSeatManager::serialValid(SP<CWLSeatResource> seatResource, uint32_t serial, bool erase) {
    if (!seatResource)
        return false;

    auto container = containerForResource(seatResource);

    ASSERT(container);

    if (container->enterSerial == serial)
        return true;

    for (auto it = container->serials.begin(); it != container->serials.end(); ++it) {
        if (*it == serial) {
            if (erase)
                container->serials.erase(it);
            return true;
        }
    }

    return false;
}

void CSeatManager::recordPointerButtonSerial(SP<CWLSeatResource> seatResource, uint32_t serial, SP<CWLSurfaceResource> surface, uint32_t button) {
    if (!seatResource || !surface || !serial)
        return;

    auto container = containerForResource(seatResource);

    ASSERT(container);

    container->pointerButtonSerials.emplace_back(SPointerButtonSerial{
        .serial  = serial,
        .button  = button,
        .surface = surface,
    });

    if (container->pointerButtonSerials.size() > MAX_SERIAL_STORE_LEN)
        container->pointerButtonSerials.erase(container->pointerButtonSerials.begin());
}

void CSeatManager::clearPointerButtonSerials(SP<CWLSeatResource> seatResource, SP<CWLSurfaceResource> surface, uint32_t button) {
    if (!seatResource || !surface)
        return;

    auto container = containerForResource(seatResource);

    ASSERT(container);

    std::erase_if(container->pointerButtonSerials, [surface, button](const auto& serial) { return serial.button == button && surfaceInTree(surface, serial.surface.lock()); });
}

bool CSeatManager::pointerButtonSerialValid(SP<CWLSeatResource> seatResource, uint32_t serial, SP<CWLSurfaceResource> surface, bool erase) {
    if (!seatResource || !surface || !serial)
        return false;

    auto container = containerForResource(seatResource);

    ASSERT(container);

    for (auto it = container->pointerButtonSerials.begin(); it != container->pointerButtonSerials.end(); ++it) {
        if (it->serial != serial)
            continue;

        const bool VALID = surfaceInTree(surface, it->surface.lock());
        if (erase)
            container->pointerButtonSerials.erase(it);

        return VALID;
    }

    return false;
}

void CSeatManager::updateCapabilities(uint32_t capabilities) {
    PROTO::seat->updateCapabilities(capabilities);
}

void CSeatManager::setMouse(SP<IPointer> MAUZ) {
    if (m_mouse == MAUZ)
        return;

    m_mouse = MAUZ;
}

void CSeatManager::setKeyboard(SP<IKeyboard> KEEB) {
    if (m_keyboard == KEEB)
        return;

    if (m_keyboard)
        m_keyboard->m_active = false;
    m_keyboard = KEEB;

    if (KEEB)
        KEEB->m_active = true;

    updateActiveKeyboardData();
}

void CSeatManager::updateActiveKeyboardData() {
    if (m_keyboard)
        PROTO::seat->updateRepeatInfo(m_keyboard->m_repeatRate, m_keyboard->m_repeatDelay);
    PROTO::seat->updateKeymap();
    PROTO::inputCapture->updateKeymap();
}

void CSeatManager::setKeyboardFocus(SP<CWLSurfaceResource> surf) {
    if (m_state.keyboardFocus == surf)
        return;

    if (!Input::mgr()->anyHidHasCap(HID_INPUT_CAPABILITY_KEYBOARD)) {
        LOG(Log::ERR, "BUG THIS: setKeyboardFocus without a valid keyboard capability");
        return;
    }

    m_listeners.keyboardSurfaceDestroy.reset();

    // Don't gate leave on m_state.keyboardFocusResource — the WP can
    // be stale. sendLeave no-ops on keyboards without m_currentSurface.
    for (auto const& k : PROTO::seat->m_keyboards) {
        if (!k)
            continue;

        k->sendMods(0, m_keyboard->m_modifiersState.latched, m_keyboard->m_modifiersState.locked, m_keyboard->m_modifiersState.group);
        k->sendLeave();
    }

    m_state.keyboardFocusResource.reset();
    m_state.keyboardFocus = surf;

    if (!surf) {
        m_events.keyboardFocusChange.emit();
        return;
    }

    wl_array keys;
    wl_array_init(&keys);
    CScopeGuard x([&keys] { wl_array_release(&keys); });

    const auto& PRESSED = Input::mgr()->getKeysFromAllKBs();
    static_assert(std::is_same_v<std::decay_t<decltype(PRESSED)>::value_type, uint32_t>, "Element type different from keycode type uint32_t");

    const auto PRESSEDARRSIZE = PRESSED.size() * sizeof(uint32_t);
    if (PRESSEDARRSIZE > 0) {
        const auto PKEYS = wl_array_add(&keys, PRESSEDARRSIZE);
        if (PKEYS)
            std::ranges::copy(PRESSED, sc<uint32_t*>(PKEYS));
    }

    auto client = surf->client();
    for (auto const& r : m_seatResources | std::views::reverse) {
        if (r->resource->client() != client)
            continue;

        m_state.keyboardFocusResource = r->resource;
        for (auto const& k : r->resource->m_keyboards) {
            if (!k)
                continue;

            k->sendEnter(surf, &keys);
            uint32_t depressed = m_keyboard->m_modifiersState.depressed;
            uint32_t latched   = m_keyboard->m_modifiersState.latched;
            uint32_t locked    = m_keyboard->m_modifiersState.locked;
            for (auto const& kb : Input::mgr()->m_keyboards) {
                if (!kb->m_enabled || !kb->shareStates() || (kb->isVirtual() && Input::mgr()->shouldIgnoreVirtualKeyboard(kb)))
                    continue;
                depressed |= kb->m_modifiersState.depressed;
                latched |= kb->m_modifiersState.latched;
                locked |= kb->m_modifiersState.locked;
            }
            k->sendMods(depressed, latched, locked, m_keyboard->m_modifiersState.group);
        }
    }

    m_listeners.keyboardSurfaceDestroy = surf->m_events.destroy.listen([this] { setKeyboardFocus(nullptr); });

    m_events.keyboardFocusChange.emit();
}

void CSeatManager::sendKeyboardKey(uint32_t timeMs, uint32_t key, wl_keyboard_key_state state_) {
    if (!m_state.keyboardFocusResource)
        return;

    for (auto const& s : m_seatResources) {
        if (s->resource->client() != m_state.keyboardFocusResource->client())
            continue;

        for (auto const& k : s->resource->m_keyboards) {
            if (!k)
                continue;

            k->sendKey(timeMs, key, state_);
        }
    }
}

void CSeatManager::sendKeyboardMods(uint32_t depressed, uint32_t latched, uint32_t locked, uint32_t group) {
    if (!m_state.keyboardFocusResource)
        return;

    for (auto const& s : m_seatResources) {
        if (s->resource->client() != m_state.keyboardFocusResource->client())
            continue;

        for (auto const& k : s->resource->m_keyboards) {
            if (!k)
                continue;

            k->sendMods(depressed, latched, locked, group);
        }
    }
}

bool CSeatManager::pointerFocusInTree(SP<CWLSurfaceResource> root) const {
    return surfaceInTree(root, m_state.pointerFocus.lock());
}

const CSeatManager::SState& CSeatManager::state() const {
    return m_state;
}

void CSeatManager::forgetKeyboardFocus() {
    m_state.keyboardFocus.reset();
    m_state.keyboardFocusResource.reset();
}

void CSeatManager::forgetPointerFocus() {
    m_state.pointerFocus.reset();
    m_state.pointerFocusResource.reset();
}

void CSeatManager::clearPointerFocusKeepDnd() {
    const auto LASTDNDFOCUS = m_state.dndPointerFocus;
    setPointerFocus(nullptr, {});
    m_state.dndPointerFocus = LASTDNDFOCUS;
}

void CSeatManager::setPointerFocus(SP<CWLSurfaceResource> surf, const Vector2D& local) {
    const bool dndActive = PROTO::data && PROTO::data->dndActive();

    if (m_state.pointerFocus == surf)
        return;

    if (dndActive && surf) {
        if (m_state.dndPointerFocus == surf)
            return;
        LOG(Log::DEBUG, "[seatmgr] Refusing pointer focus during an active dnd, but setting dndPointerFocus");
        m_state.dndPointerFocus = surf;
        m_events.dndPointerFocusChange.emit();
        return;
    }

    if (!Input::mgr()->anyHidHasCap(HID_INPUT_CAPABILITY_POINTER)) {
        LOG(Log::ERR, "BUG THIS: setPointerFocus without a valid pointer input");
        return;
    }

    if (Input::mgr()->pointerConstraints().preservesPointerFocus(surf))
        return;

    m_listeners.pointerSurfaceDestroy.reset();

    Input::mgr()->pointerConstraints().release();

    for (auto const& p : PROTO::seat->m_pointers) {
        if (!p)
            continue;

        p->sendLeave();
    }

    auto lastPointerFocusResource = m_state.pointerFocusResource;

    m_state.dndPointerFocus.reset();
    m_state.pointerFocusResource.reset();
    m_state.pointerFocus = surf;

    if (!surf) {
        sendPointerFrame(lastPointerFocusResource);
        m_events.pointerFocusChange.emit();
        return;
    }

    m_state.dndPointerFocus = surf;

    auto client = surf->client();
    for (auto const& r : m_seatResources | std::views::reverse) {
        if (r->resource->client() != client)
            continue;

        m_state.pointerFocusResource = r->resource;
        for (auto const& p : r->resource->m_pointers) {
            if (!p)
                continue;

            p->sendEnter(surf, local);
        }
    }

    if (m_state.pointerFocusResource != lastPointerFocusResource)
        sendPointerFrame(lastPointerFocusResource);

    sendPointerFrame();

    m_listeners.pointerSurfaceDestroy = surf->m_events.destroy.listen([this] { setPointerFocus(nullptr, {}); });

    m_events.pointerFocusChange.emit();
    m_events.dndPointerFocusChange.emit();
}

void CSeatManager::sendPointerMotion(uint32_t timeMs, const Vector2D& local) {
    if (!m_state.pointerFocusResource || Input::mgr()->pointerConstraints().blocksAbsoluteMotion())
        return;

    for (auto const& s : m_seatResources) {
        if (s->resource->client() != m_state.pointerFocusResource->client())
            continue;

        for (auto const& p : s->resource->m_pointers) {
            if (!p)
                continue;

            p->sendMotion(timeMs, local);
        }
    }

    m_lastLocalCoords = local;
}

void CSeatManager::sendPointerButton(uint32_t timeMs, uint32_t key, wl_pointer_button_state state_) {
    if (!m_state.pointerFocusResource || (PROTO::data && PROTO::data->dndActive()))
        return;

    for (auto const& s : m_seatResources) {
        if (s->resource->client() != m_state.pointerFocusResource->client())
            continue;

        for (auto const& p : s->resource->m_pointers) {
            if (!p)
                continue;

            p->sendButton(timeMs, key, state_);
        }
    }
}

void CSeatManager::sendPointerFrame() {
    if (!m_state.pointerFocusResource)
        return;

    sendPointerFrame(m_state.pointerFocusResource);
}

void CSeatManager::sendPointerFrame(WP<CWLSeatResource> pResource) {
    if (!pResource)
        return;

    for (auto const& s : m_seatResources) {
        if (s->resource->client() != pResource->client())
            continue;

        for (auto const& p : s->resource->m_pointers) {
            if (!p)
                continue;

            p->sendFrame();
        }
    }
}

void CSeatManager::sendPointerAxis(uint32_t timeMs, wl_pointer_axis axis, double value, int32_t discrete, int32_t value120, wl_pointer_axis_source source,
                                   wl_pointer_axis_relative_direction relative) {
    if (!m_state.pointerFocusResource)
        return;

    for (auto const& s : m_seatResources) {
        if (s->resource->client() != m_state.pointerFocusResource->client())
            continue;

        for (auto const& p : s->resource->m_pointers) {
            if (!p)
                continue;

            p->sendAxis(timeMs, axis, value);
            p->sendAxisSource(source);
            p->sendAxisRelativeDirection(axis, relative);

            if (source == 0) {
                if (p->version() >= 8)
                    p->sendAxisValue120(axis, value120);
                else
                    p->sendAxisDiscrete(axis, discrete);
            } else if (value == 0)
                p->sendAxisStop(timeMs, axis);
        }
    }
}

void CSeatManager::sendTouchDown(SP<CWLSurfaceResource> surf, uint32_t timeMs, int32_t id, const Vector2D& local) {
    if (!surf)
        return;

    m_listeners.touchSurfaceDestroy.reset();

    m_state.touchFocusResource.reset();
    m_state.touchFocus = surf;

    auto client = surf->client();
    for (auto const& r : m_seatResources | std::views::reverse) {
        if (r->resource->client() != client)
            continue;

        m_state.touchFocusResource = r->resource;
        for (auto const& t : r->resource->m_touches) {
            if (!t)
                continue;

            t->sendDown(surf, timeMs, id, local);
        }
    }

    m_listeners.touchSurfaceDestroy = surf->m_events.destroy.listen([this, timeMs, id] { sendTouchUp(timeMs + 10, id); });

    m_touchLocks++;

    if (m_touchLocks <= 1)
        m_events.touchFocusChange.emit();
}

void CSeatManager::sendTouchUp(uint32_t timeMs, int32_t id) {
    if (!m_state.touchFocusResource || m_touchLocks <= 0)
        return;

    auto client = m_state.touchFocusResource->client();
    for (auto const& r : m_seatResources | std::views::reverse) {
        if (r->resource->client() != client)
            continue;

        m_state.touchFocusResource = r->resource;
        for (auto const& t : r->resource->m_touches) {
            if (!t)
                continue;

            t->sendUp(timeMs, id);
        }
    }

    m_touchLocks--;

    if (m_touchLocks <= 0)
        m_events.touchFocusChange.emit();
}

void CSeatManager::sendTouchMotion(uint32_t timeMs, int32_t id, const Vector2D& local) {
    if (!m_state.touchFocusResource)
        return;

    for (auto const& s : m_seatResources) {
        if (s->resource->client() != m_state.touchFocusResource->client())
            continue;

        for (auto const& t : s->resource->m_touches) {
            if (!t)
                continue;

            t->sendMotion(timeMs, id, local);
        }
    }
}

void CSeatManager::sendTouchFrame() {
    if (!m_state.touchFocusResource)
        return;

    for (auto const& s : m_seatResources) {
        if (s->resource->client() != m_state.touchFocusResource->client())
            continue;

        for (auto const& t : s->resource->m_touches) {
            if (!t)
                continue;

            t->sendFrame();
        }
    }
}

void CSeatManager::sendTouchCancel() {
    if (!m_state.touchFocusResource)
        return;

    for (auto const& s : m_seatResources) {
        if (s->resource->client() != m_state.touchFocusResource->client())
            continue;

        for (auto const& t : s->resource->m_touches) {
            if (!t)
                continue;

            t->sendCancel();
        }
    }
}

void CSeatManager::sendTouchShape(int32_t id, const Vector2D& shape) {
    if (!m_state.touchFocusResource)
        return;

    for (auto const& s : m_seatResources) {
        if (s->resource->client() != m_state.touchFocusResource->client())
            continue;

        for (auto const& t : s->resource->m_touches) {
            if (!t)
                continue;

            t->sendShape(id, shape);
        }
    }
}

void CSeatManager::sendTouchOrientation(int32_t id, double angle) {
    if (!m_state.touchFocusResource)
        return;

    for (auto const& s : m_seatResources) {
        if (s->resource->client() != m_state.touchFocusResource->client())
            continue;

        for (auto const& t : s->resource->m_touches) {
            if (!t)
                continue;

            t->sendOrientation(id, angle);
        }
    }
}

void CSeatManager::refocusGrab(bool keyboard, bool pointer) {
    if (!m_seatGrab || (!keyboard && !pointer))
        return;

    if (!m_seatGrab->m_surfs.empty()) {
        // try to find a surf in focus first
        const auto MOUSE = Input::mgr()->getMouseCoordsInternal();
        for (auto const& s : m_seatGrab->m_surfs) {
            auto surf = s.surface.lock();
            if (!surf || !surf->m_mapped)
                continue;

            auto hlSurf = Desktop::View::CWLSurface::fromResource(surf);
            if (!hlSurf)
                continue;

            auto b = hlSurf->getSurfaceBoxGlobal();
            if (!b.has_value())
                continue;

            if (!b->containsPoint(MOUSE))
                continue;

            if (keyboard)
                Desktop::focusState()->rawSurfaceFocus(surf);
            if (pointer)
                setPointerFocus(surf, MOUSE - b->pos());
            return;
        }

        SP<CWLSurfaceResource> surf = m_seatGrab->m_surfs.front().surface.lock();
        if (keyboard) {
            SP<CWLSurfaceResource> kbSurf = nullptr;
            for (auto const& s : m_seatGrab->m_surfs) {
                auto candidate = s.surface.lock();
                if (!candidate || !candidate->m_mapped)
                    continue;

                kbSurf = candidate;
                break;
            }

            if (kbSurf)
                Desktop::focusState()->rawSurfaceFocus(kbSurf);
            else
                Desktop::focusState()->clearSurfaceFocus();
        }
        if (pointer)
            setPointerFocus(surf, {});
    }
}

void CSeatManager::onSetCursor(SP<CWLSeatResource> seatResource, uint32_t serial, SP<CWLSurfaceResource> surf, const Vector2D& hotspot) {
    if (!m_state.pointerFocusResource || !seatResource || seatResource->client() != m_state.pointerFocusResource->client()) {
        LOG(Log::DEBUG, "[seatmgr] Rejecting a setCursor because the client ain't in focus");
        return;
    }

    // TODO: fix this. Probably should be done in the CWlPointer as the serial could be lost by us.
    // if (!serialValid(seatResource, serial)) {
    //     LOG(Log::DEBUG, "[seatmgr] Rejecting a setCursor because the serial is invalid");
    //     return;
    // }

    m_events.setCursor.emit(SSetCursorEvent{surf, hotspot});
}

SP<CWLSeatResource> CSeatManager::seatResourceForClient(wl_client* client) {
    return PROTO::seat->seatResourceForClient(client);
}

void CSeatManager::setCurrentSelection(SP<IDataSource> source) {
    if (source == m_selection.currentSelection) {
        LOG(Log::WARN, "[seat] duplicated setCurrentSelection?");
        return;
    }

    m_selection.destroySelection.reset();

    if (m_selection.currentSelection)
        m_selection.currentSelection->cancelled();

    if (!source) {
        PROTO::data->setSelection(nullptr);
        PROTO::dataWlr->setSelection(nullptr, false);
        PROTO::extDataDevice->setSelection(nullptr, false);
    }

    m_selection.currentSelection = source;

    if (source) {
        m_selection.destroySelection = source->m_events.destroy.listen([this] { setCurrentSelection(nullptr); });
        PROTO::data->setSelection(source);
        PROTO::dataWlr->setSelection(source, false);
        PROTO::extDataDevice->setSelection(source, false);
    }

    m_events.setSelection.emit();
}

void CSeatManager::setCurrentPrimarySelection(SP<IDataSource> source) {
    if (source == m_selection.currentPrimarySelection) {
        LOG(Log::WARN, "[seat] duplicated setCurrentPrimarySelection?");
        return;
    }

    m_selection.destroyPrimarySelection.reset();

    if (m_selection.currentPrimarySelection)
        m_selection.currentPrimarySelection->cancelled();

    if (!source) {
        PROTO::primarySelection->setSelection(nullptr);
        PROTO::dataWlr->setSelection(nullptr, true);
        PROTO::extDataDevice->setSelection(nullptr, true);
    }

    m_selection.currentPrimarySelection = source;

    if (source) {
        m_selection.destroyPrimarySelection = source->m_events.destroy.listen([this] { setCurrentPrimarySelection(nullptr); });
        PROTO::primarySelection->setSelection(source);
        PROTO::dataWlr->setSelection(source, true);
        PROTO::extDataDevice->setSelection(source, true);
    }

    m_events.setPrimarySelection.emit();
}

void CSeatManager::setGrab(SP<CSeatGrab> grab) {
    // Do not grab when we have a lockscreen - no surface should grab in those cases.
    if (SessionLock::mgr()->isSessionLocked() && grab)
        return;

    if (m_seatGrab) {
        auto oldGrab = m_seatGrab;

        // Try to find the parent window or layer surface from the grab
        PHLWINDOW parentWindow;
        PHLLS     parentLayer;
        if (oldGrab && !oldGrab->m_surfs.empty()) {
            // Try to find the surface that had focus when the grab ended
            SP<CWLSurfaceResource> focusedSurf;
            auto                   keyboardFocus = m_state.keyboardFocus.lock();
            auto                   pointerFocus  = m_state.pointerFocus.lock();

            // Check if keyboard or pointer focus is in the grab
            for (auto const& s : oldGrab->m_surfs) {
                auto surf = s.surface.lock();
                if (surf && (surf == keyboardFocus || surf == pointerFocus)) {
                    focusedSurf = surf;
                    break;
                }
            }

            // Fall back to first surface if no focused surface found
            if (!focusedSurf)
                focusedSurf = oldGrab->m_surfs.front().surface.lock();

            if (focusedSurf) {
                auto hlSurface = Desktop::View::CWLSurface::fromResource(focusedSurf);
                if (hlSurface) {
                    auto popup = Desktop::View::CPopup::fromView(hlSurface->view());
                    if (popup) {
                        auto t1Owner = popup->getT1Owner();
                        if (t1Owner) {
                            parentWindow = Desktop::View::CWindow::fromView(t1Owner->view());
                            if (!parentWindow)
                                parentLayer = Desktop::View::CLayerSurface::fromView(t1Owner->view());
                        }
                    }
                }
            }
        }

        m_seatGrab.reset();

        if (parentLayer && parentLayer->m_layerSurface->m_current.keyboardInteractivity != ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE) {
            Desktop::focusState()->rawSurfaceFocus(parentLayer->wlSurface()->resource());
        } else {
            static auto PFOLLOWMOUSE = CConfigValue<Config::INTEGER>("input:follow_mouse");
            if (*PFOLLOWMOUSE == 0 || *PFOLLOWMOUSE == 2 || *PFOLLOWMOUSE == 3) {
                const auto PMONITOR = State::monitorState()->query().vec(Input::mgr()->getMouseCoordsInternal()).run();

                // If this was a popup grab, focus its parent window to maintain context
                if (validMapped(parentWindow)) {
                    Desktop::focusState()->rawWindowFocus(parentWindow, Desktop::FOCUS_REASON_FFM);
                    LOG(Log::DEBUG, "[seatmgr] Refocused popup parent window {} (follow_mouse={})", parentWindow->metadata().title(), *PFOLLOWMOUSE);
                } else
                    Input::mgr()->refocusLastWindow(PMONITOR);
            } else
                Input::mgr()->refocus();
        }

        auto                          currentFocus = m_state.keyboardFocus.lock();
        auto                          refocus      = !currentFocus;

        SP<Desktop::View::CWLSurface> surf;
        PHLLS                         layer;

        if (!refocus) {
            surf  = Desktop::View::CWLSurface::fromResource(currentFocus);
            layer = surf ? Desktop::View::CLayerSurface::fromView(surf->view()) : nullptr;
        }

        if (!refocus && !layer) {
            auto popup = surf ? Desktop::View::CPopup::fromView(surf->view()) : nullptr;
            if (popup) {
                auto parent = popup->getT1Owner();
                layer       = Desktop::View::CLayerSurface::fromView(parent->view());
            }
        }

        if (!refocus && layer)
            refocus = layer->m_keyboardInteractivity == ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE;

        if (refocus) {
            auto candidate = Desktop::focusState()->window();

            if (candidate && candidate->m_workspace && candidate->m_workspace->isVisibleNotCovered())
                Desktop::focusState()->rawWindowFocus(candidate, Desktop::FOCUS_REASON_FFM);
            else {
                const auto PMONITOR = State::monitorState()->query().vec(Input::mgr()->getMouseCoordsInternal()).run();
                Input::mgr()->refocusLastWindow(PMONITOR);
            }
        }

        if (oldGrab->m_onEnd)
            oldGrab->m_onEnd();
    }

    if (!grab)
        return;

    m_seatGrab = grab;

    refocusGrab(grab->m_keyboard, grab->m_pointer);
}

void CSeatManager::resendEnterEvents() {
    SP<CWLSurfaceResource> kb = m_state.keyboardFocus.lock();
    SP<CWLSurfaceResource> pt = m_state.pointerFocus.lock();

    auto                   last = m_lastLocalCoords;

    setKeyboardFocus(nullptr);
    setPointerFocus(nullptr, {});

    setKeyboardFocus(kb);
    setPointerFocus(pt, last);
}

bool CSeatGrab::accepts(SP<CWLSurfaceResource> surf) {
    if (!m_includeSubsurfaces)
        return std::ranges::find(m_surfs, surf, &SGrabSurface::surface) != m_surfs.end();

    return std::ranges::any_of(m_surfs, [&surf](const auto& root) { return surfaceInTree(root.surface.lock(), surf); });
}

void CSeatGrab::add(SP<CWLSurfaceResource> surf) {
    if (!surf)
        return;

    auto& entry   = m_surfs.emplace_back();
    entry.surface = surf;
    entry.map     = surf->m_events.map.listen([this, surface = entry.surface] {
        if (!m_keyboard || Seat::mgr()->m_seatGrab.get() != this)
            return;

        const auto FOCUSED = Seat::mgr()->m_keyboard ? Seat::mgr()->state().keyboardFocus.lock() : Desktop::focusState()->surface();
        if (FOCUSED && FOCUSED->m_mapped)
            return;

        // The role may not have updated its geometry yet, so avoid pointer hit testing here.
        if (const auto MAPPED = surface.lock(); MAPPED && MAPPED->m_mapped)
            Desktop::focusState()->rawSurfaceFocus(MAPPED);
    });
}

void CSeatGrab::remove(SP<CWLSurfaceResource> surf) {
    if (!std::erase_if(m_surfs, [&surf](const auto& entry) { return entry.surface == surf; }) || Seat::mgr()->m_seatGrab.get() != this)
        return;

    const auto lostFocus = [&](SP<CWLSurfaceResource> focus) {
        if (!m_includeSubsurfaces)
            return focus && focus == surf;
        return surfaceInTree(surf, focus) && !accepts(focus);
    };
    const auto& state = Seat::mgr()->state();
    Seat::mgr()->refocusGrab(m_keyboard && lostFocus(state.keyboardFocus.lock()), m_pointer && lostFocus(state.pointerFocus.lock()));
}

void CSeatGrab::setCallback(std::function<void()> onEnd_) {
    m_onEnd = std::move(onEnd_);
}

void CSeatGrab::clear() {
    m_surfs.clear();
}
