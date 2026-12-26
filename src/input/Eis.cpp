#include "Eis.hpp"

#include "Compositor.hpp"
#include "devices/IKeyboard.hpp"
#include "seat/SeatManager.hpp"
#include "state/MonitorState.hpp"
#include "output/Monitor.hpp"

#if defined(__OpenBSD__) || defined(__FreeBSD__)
#include <stdlib.h>
#else
#include <alloca.h>
#endif

#include <cstdint>
#include <hyprutils/os/FileDescriptor.hpp>
#include <libeis.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-server-core.h>

static std::string currentKeymap() {
    const auto KEYBOARD = Seat::mgr()->m_keyboard.lock();
    return KEYBOARD ? KEYBOARD->m_xkbKeymapString : "";
}

// libei does not guarantee a client name
static const char* getClientName(eis_client* client) {
    const char* name = client ? eis_client_get_name(client) : nullptr;
    return name ? name : "<unnamed>";
}

CEis::CEis(std::string socketName) {
    LOG(Log::INFO, "[EIS] Init socket: {}", socketName);

    const char* xdg = getenv("XDG_RUNTIME_DIR");
    if (xdg)
        m_socketPath = std::format("{}/{}", xdg, socketName);

    if (m_socketPath.empty()) {
        LOG(Log::ERR, "[EIS] Socket path is empty");
        return;
    }

    m_eisCtx = eis_new(nullptr);
    if (!m_eisCtx) {
        LOG(Log::ERR, "[EIS] Cannot create eis context");
        return;
    }

    if (eis_setup_backend_socket(m_eisCtx, m_socketPath.c_str())) {
        LOG(Log::ERR, "[EIS] Cannot init eis socket on {}", m_socketPath);
        return;
    }
    LOG(Log::INFO, "[EIS] Listening on {}", m_socketPath);

    m_eventSource = wl_event_loop_add_fd(
        Core::compositor()->m_wlEventLoop, eis_get_fd(m_eisCtx), WL_EVENT_READABLE, [](int fd, uint32_t mask, void* data) { return ((CEis*)data)->pollEvents(); }, this);
}

CEis::~CEis() {
    if (m_eventSource)
        wl_event_source_remove(m_eventSource);

    clearPointer();
    clearKeyboard();

    if (m_client.m_seat)
        eis_seat_unref(m_client.m_seat);

    if (m_client.m_handle)
        eis_client_disconnect(m_client.m_handle);

    if (m_eisCtx) {
        LOG(Log::INFO, "[EIS] Server fd {} destroyed", eis_get_fd(m_eisCtx));
        eis_unref(m_eisCtx);
    }
}

int CEis::pollEvents() {
    if (!m_eisCtx)
        return 0;

    eis_dispatch(m_eisCtx);

    //Pull every available events
    while (true) {
        eis_event* e = eis_get_event(m_eisCtx);

        if (!e) {
            eis_event_unref(e);
            break;
        }

        int rc = onEvent(e);
        eis_event_unref(e);
        if (rc != 0)
            break;
    }

    return 0;
}

int CEis::onEvent(eis_event* e) {
    eis_client* eisClient = nullptr;
    eis_seat*   seat      = nullptr;
    eis_device* device    = nullptr;

    switch (eis_event_get_type(e)) {
        case EIS_EVENT_CLIENT_CONNECT:
            eisClient = eis_event_get_client(e);
            LOG(Log::INFO, "[EIS] {} client connected: {}", eis_client_is_sender(eisClient) ? "Sender" : "Receiver", getClientName(eisClient));

            if (eis_client_is_sender(eisClient)) {
                LOG(Log::WARN, "[EIS] Unexpected sender client {} connected to input capture session", getClientName(eisClient));
                eis_client_disconnect(eisClient);
                return 0;
            }

            if (m_client.m_handle) {
                LOG(Log::WARN, "[EIS] Unexpected additional client {} connected to input capture session", getClientName(eisClient));
                eis_client_disconnect(eisClient);
                return 0;
            }

            m_client.m_handle = eisClient;

            eis_client_connect(eisClient);
            LOG(Log::INFO, "[EIS] Creating new default seat");
            seat = eis_client_new_seat(eisClient, "default");

            eis_seat_configure_capability(seat, EIS_DEVICE_CAP_POINTER);
            eis_seat_configure_capability(seat, EIS_DEVICE_CAP_BUTTON);
            eis_seat_configure_capability(seat, EIS_DEVICE_CAP_SCROLL);
            eis_seat_configure_capability(seat, EIS_DEVICE_CAP_KEYBOARD);
            eis_seat_add(seat);
            m_client.m_seat = seat;
            break;
        case EIS_EVENT_CLIENT_DISCONNECT:
            eisClient = eis_event_get_client(e);
            LOG(Log::INFO, "[EIS] {} disconnected", getClientName(eisClient));
            eis_client_disconnect(eisClient);

            eis_seat_unref(m_client.m_seat);
            clearPointer();
            clearKeyboard();
            m_client.m_seat   = nullptr;
            m_client.m_handle = nullptr;
            break;
        case EIS_EVENT_SEAT_BIND:
            LOG(Log::INFO, "[EIS] Binding seats...");

            if (eis_event_seat_has_capability(e, EIS_DEVICE_CAP_POINTER) && eis_event_seat_has_capability(e, EIS_DEVICE_CAP_BUTTON) &&
                eis_event_seat_has_capability(e, EIS_DEVICE_CAP_SCROLL))
                ensurePointer();
            else
                clearPointer();

            if (eis_event_seat_has_capability(e, EIS_DEVICE_CAP_KEYBOARD))
                ensureKeyboard();
            else
                clearKeyboard();
            break;
        case EIS_EVENT_DEVICE_CLOSED:
            device = eis_event_get_device(e);
            if (device == m_client.m_pointer)
                clearPointer();
            else if (device == m_client.m_keyboard) {
                clearKeyboard();
            } else
                LOG(Log::WARN, "[EIS] Unknown device to close");
            break;
        default: return 0;
    }
    return 0;
}

void CEis::ensurePointer() {
    if (m_client.m_pointer)
        return;
    if (!m_client.m_seat)
        return;

    LOG(Log::INFO, "[EIS] Creating pointer");
    eis_device* pointer = eis_seat_new_device(m_client.m_seat);
    eis_device_configure_name(pointer, "captured relative pointer");
    eis_device_configure_capability(pointer, EIS_DEVICE_CAP_POINTER);
    eis_device_configure_capability(pointer, EIS_DEVICE_CAP_BUTTON);
    eis_device_configure_capability(pointer, EIS_DEVICE_CAP_SCROLL);

    for (auto const& o : State::monitorState()->monitors()) {
        eis_region* r = eis_device_new_region(pointer);

        eis_region_set_offset(r, o->m_position.x, o->m_position.y);
        eis_region_set_size(r, o->m_size.x, o->m_size.y);
        eis_region_set_physical_scale(r, o->m_scale);
        eis_region_add(r);
        eis_region_unref(r);
    }

    eis_device_add(pointer);
    eis_device_resume(pointer);

    m_client.m_pointer = pointer;
}

void CEis::ensureKeyboard() {
    if (m_client.m_keyboard)
        return;
    if (!m_client.m_seat)
        return;

    LOG(Log::INFO, "[EIS] Creating keyboard");
    eis_device* keyboard = eis_seat_new_device(m_client.m_seat);
    eis_device_configure_name(keyboard, "captured keyboard");
    eis_device_configure_capability(keyboard, EIS_DEVICE_CAP_KEYBOARD);

    m_lastKeymap = currentKeymap();

    SKeymap _keymap = getKeymap();
    if (_keymap.m_fd != -1) {
        LOG(Log::INFO, "[EIS] Using keymap {}", _keymap.m_fd, _keymap.m_size);
        eis_keymap* eis_keymap = eis_device_new_keymap(keyboard, EIS_KEYMAP_TYPE_XKB, _keymap.m_fd, _keymap.m_size);
        if (eis_keymap) {
            eis_keymap_add(eis_keymap);
            eis_keymap_unref(eis_keymap);
        } else {
            LOG(Log::INFO, "[EIS] Cannot open keymap");
        }
    }

    eis_device_add(keyboard);
    eis_device_resume(keyboard);

    m_client.m_keyboard = keyboard;
}

CEis::SKeymap CEis::getKeymap() {
    SKeymap       _keymap = {.m_fd = -1, .m_size = -1};

    SP<IKeyboard> keyboard = Seat::mgr()->m_keyboard.lock();
    if (!keyboard)
        return _keymap;

    int32_t size   = keyboard->m_xkbKeymapString.length() + 1;
    int     fd     = keyboard->m_xkbKeymapFD.get();
    _keymap.m_size = size;
    _keymap.m_fd   = fd;
    return _keymap;
}

void CEis::clearPointer() {
    if (!m_client.m_pointer)
        return;
    LOG(Log::INFO, "[EIS] Clearing pointer");

    eis_device_remove(m_client.m_pointer);
    eis_device_unref(m_client.m_pointer);
    m_client.m_pointer = nullptr;
}

void CEis::clearKeyboard() {
    if (!m_client.m_keyboard)
        return;
    LOG(Log::INFO, "[EIS] Clearing keyboard");

    eis_device_remove(m_client.m_keyboard);
    eis_device_unref(m_client.m_keyboard);
    m_client.m_keyboard = nullptr;
}

int CEis::getFileDescriptor() {
    if (!m_eisCtx)
        return -1;

    return eis_backend_fd_add_client(m_eisCtx);
}

void CEis::startEmulating(int sequence) {
    LOG(Log::INFO, "[EIS] Start Emulating");

    if (m_client.m_pointer)
        eis_device_start_emulating(m_client.m_pointer, sequence);

    if (m_client.m_keyboard)
        eis_device_start_emulating(m_client.m_keyboard, sequence);
}

void CEis::stopEmulating() {
    LOG(Log::INFO, "[EIS] Stop Emulating");

    if (m_client.m_pointer)
        eis_device_stop_emulating(m_client.m_pointer);

    if (m_client.m_keyboard)
        eis_device_stop_emulating(m_client.m_keyboard);
}

void CEis::resetKeyboard() {
    if (!m_client.m_keyboard) //We don't re-create the keyboard if it doesn't exist
        return;

    // switching between keyboards with the same keymap doesn't need a new device
    if (currentKeymap() == m_lastKeymap)
        return;

    clearKeyboard();
    ensureKeyboard();
}

void CEis::resetPointer() {
    if (!m_client.m_pointer) //We don't re-create the pointer if it doesn't exist
        return;
    clearPointer();
    ensurePointer();
}

void CEis::sendMotion(double x, double y) {
    if (!m_client.m_pointer)
        return;
    eis_device_pointer_motion(m_client.m_pointer, x, y);
}

void CEis::sendKey(uint32_t key, bool pressed) {
    if (!m_client.m_keyboard)
        return;
    uint64_t now = eis_now(m_eisCtx);
    eis_device_keyboard_key(m_client.m_keyboard, key, pressed);
    eis_device_frame(m_client.m_keyboard, now);
}

void CEis::sendModifiers(uint32_t modsDepressed, uint32_t modsLatched, uint32_t modsLocked, uint32_t group) {
    if (!m_client.m_keyboard)
        return;
    uint64_t now = eis_now(m_eisCtx);
    eis_device_keyboard_send_xkb_modifiers(m_client.m_keyboard, modsDepressed, modsLatched, modsLocked, group);
    eis_device_frame(m_client.m_keyboard, now);
}

void CEis::sendButton(uint32_t button, bool pressed) {
    if (!m_client.m_pointer)
        return;
    eis_device_button_button(m_client.m_pointer, button, pressed);
}

void CEis::sendScrollDiscrete(int32_t x, int32_t y) {
    if (!m_client.m_pointer)
        return;
    eis_device_scroll_discrete(m_client.m_pointer, x, y);
}

void CEis::sendScrollDelta(double x, double y) {
    if (!m_client.m_pointer)
        return;
    eis_device_scroll_delta(m_client.m_pointer, x, y);
}

void CEis::sendScrollStop(bool x, bool y) {
    if (!m_client.m_pointer)
        return;
    eis_device_scroll_stop(m_client.m_pointer, x, y);
}

void CEis::sendPointerFrame() {
    if (!m_client.m_pointer)
        return;
    uint64_t now = eis_now(m_eisCtx);
    eis_device_frame(m_client.m_pointer, now);
}
