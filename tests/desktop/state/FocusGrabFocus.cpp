#include <Compositor.hpp>
#include <desktop/state/FocusState.hpp>
#include <devices/IKeyboard.hpp>
#include <event/EventBus.hpp>
#include <eventLoop/EventLoopManager.hpp>
#include <input/InputManager.hpp>
#include <pointer/PointerManager.hpp>
#include <pointer/cursor/CursorShapeOverrideController.hpp>
#include <protocols/CursorShape.hpp>
#include <protocols/FocusGrab.hpp>
#include <protocols/IdleInhibit.hpp>
#include <protocols/InputMethodV2.hpp>
#include <protocols/LockNotify.hpp>
#include <protocols/PresentationTime.hpp>
#include <protocols/SessionLock.hpp>
#include <protocols/TextInputV1.hpp>
#include <protocols/TextInputV3.hpp>
#include <protocols/VirtualKeyboard.hpp>
#include <protocols/VirtualPointer.hpp>
#include <protocols/core/Compositor.hpp>
#include <protocols/core/Seat.hpp>
#include <seat/SeatManager.hpp>
#include <sessionLock/SessionLockManager.hpp>

#include <gtest/gtest.h>
#include <hyprutils/os/FileDescriptor.hpp>
#include <sys/socket.h>
#include <array>
#include <cerrno>
#include <memory>

using namespace Hyprutils::OS;

class CTestFocusGrabKeyboard : public IKeyboard {
  public:
    bool isVirtual() const override {
        return false;
    }

    SP<Aquamarine::IKeyboard> aq() override {
        return nullptr;
    }
};

class CFocusGrabFocusTest : public ::testing::Test {
  protected:
    void SetUp() override {
        m_display.reset(wl_display_create());
        ASSERT_TRUE(m_display);

        std::array<int, 2> sockets = {
            -1,
            -1,
        };
        ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets.data()), 0);
        CFileDescriptor server{sockets[0]};
        m_socket = CFileDescriptor{sockets[1]};
        m_client = wl_client_create(m_display.get(), server.get());
        ASSERT_NE(m_client, nullptr);
        server.take();

        m_previousCompositor          = std::move(Core::compositor());
        m_previousEventLoop           = std::move(EventLoop::mgr());
        m_previousEventBus            = std::move(Event::bus());
        m_previousPresentation        = std::move(PROTO::presentation);
        m_previousSeatProtocol        = std::move(PROTO::seat);
        m_previousCursorShape         = std::move(PROTO::cursorShape);
        m_previousIdleInhibit         = std::move(PROTO::idleInhibit);
        m_previousVirtualKeyboard     = std::move(PROTO::virtualKeyboard);
        m_previousVirtualPointer      = std::move(PROTO::virtualPointer);
        m_previousTextInputV1         = std::move(PROTO::textInputV1);
        m_previousTextInputV3         = std::move(PROTO::textInputV3);
        m_previousIME                 = std::move(PROTO::ime);
        m_previousLockNotify          = std::move(PROTO::lockNotify);
        m_previousSessionLockProtocol = std::move(PROTO::sessionLock);
        m_previousSeatManager         = std::move(Seat::mgr());
        m_previousSessionLockManager  = std::move(SessionLock::mgr());
        m_previousOverrideController  = std::move(Pointer::Cursor::overrideController());
        m_previousPointerManager      = std::move(Pointer::mgr());
        m_previousInput               = std::move(Input::mgr());
        m_installedGlobals            = true;

        Event::bus()                          = makeUnique<Event::CEventBus>();
        Core::compositor()                    = makeUnique<Core::CCompositor>(true);
        Core::compositor()->m_wlDisplay       = m_display.get();
        Core::compositor()->m_isShuttingDown  = true;
        EventLoop::mgr()                      = makeUnique<EventLoop::CEventLoopManager>(m_display.get(), wl_display_get_event_loop(m_display.get()));
        PROTO::presentation                   = makeUnique<CPresentationProtocol>(&wp_presentation_interface, 2, "focus-grab-test-presentation");
        PROTO::seat                           = makeUnique<CWLSeatProtocol>(&wl_seat_interface, 9, "focus-grab-test-seat");
        PROTO::cursorShape                    = makeUnique<CCursorShapeProtocol>(&wp_cursor_shape_manager_v1_interface, 1, "focus-grab-test-cursor");
        PROTO::idleInhibit                    = makeUnique<CIdleInhibitProtocol>(&zwp_idle_inhibit_manager_v1_interface, 1, "focus-grab-test-idle");
        PROTO::virtualKeyboard                = makeUnique<CVirtualKeyboardProtocol>(&zwp_virtual_keyboard_manager_v1_interface, 1, "focus-grab-test-keyboard");
        PROTO::virtualPointer                 = makeUnique<CVirtualPointerProtocol>(&zwlr_virtual_pointer_manager_v1_interface, 1, "focus-grab-test-pointer");
        PROTO::textInputV1                    = makeUnique<CTextInputV1Protocol>(&zwp_text_input_manager_v1_interface, 1, "focus-grab-test-text-v1");
        PROTO::textInputV3                    = makeUnique<CTextInputV3Protocol>(&zwp_text_input_manager_v3_interface, 1, "focus-grab-test-text-v3");
        PROTO::ime                            = makeUnique<CInputMethodV2Protocol>(&zwp_input_method_manager_v2_interface, 1, "focus-grab-test-ime");
        PROTO::sessionLock                    = makeUnique<CSessionLockProtocol>(&ext_session_lock_manager_v1_interface, 1, "focus-grab-test-lock");
        PROTO::lockNotify                     = makeUnique<CLockNotifyProtocol>(&hyprland_lock_notifier_v1_interface, 1, "focus-grab-test-lock-notify");
        Seat::mgr()                           = makeUnique<Seat::CSeatManager>();
        SessionLock::mgr()                    = makeUnique<SessionLock::CSessionLockManager>();
        Pointer::Cursor::overrideController() = makeUnique<Pointer::Cursor::CShapeOverrideController>();
        Pointer::mgr()                        = makeUnique<Pointer::CPointerManager>();
        Input::mgr()                          = makeUnique<Input::CInputManager>();

        m_keyboard = makeShared<CTestFocusGrabKeyboard>();
        Input::mgr()->m_hids.emplace_back(m_keyboard);
        Seat::mgr()->m_keyboard = m_keyboard;
        Desktop::focusState()->resetWindowFocus();
    }

    void TearDown() override {
        Desktop::focusState()->resetWindowFocus();
        m_textInputs.clear();
        m_imes.clear();

        if (m_display)
            wl_display_destroy_clients(m_display.get());

        if (!m_installedGlobals)
            return;

        Input::mgr()                          = std::move(m_previousInput);
        Pointer::mgr()                        = std::move(m_previousPointerManager);
        Pointer::Cursor::overrideController() = std::move(m_previousOverrideController);
        SessionLock::mgr()                    = std::move(m_previousSessionLockManager);
        Seat::mgr()                           = std::move(m_previousSeatManager);
        PROTO::lockNotify                     = std::move(m_previousLockNotify);
        PROTO::sessionLock                    = std::move(m_previousSessionLockProtocol);
        PROTO::ime                            = std::move(m_previousIME);
        PROTO::textInputV3                    = std::move(m_previousTextInputV3);
        PROTO::textInputV1                    = std::move(m_previousTextInputV1);
        PROTO::virtualPointer                 = std::move(m_previousVirtualPointer);
        PROTO::virtualKeyboard                = std::move(m_previousVirtualKeyboard);
        PROTO::idleInhibit                    = std::move(m_previousIdleInhibit);
        PROTO::cursorShape                    = std::move(m_previousCursorShape);
        PROTO::seat                           = std::move(m_previousSeatProtocol);
        PROTO::presentation                   = std::move(m_previousPresentation);
        EventLoop::mgr()                      = std::move(m_previousEventLoop);
        Core::compositor()                    = std::move(m_previousCompositor);
        Event::bus()                          = std::move(m_previousEventBus);
    }

    SP<CWLSurfaceResource> surface() {
        auto surface          = makeShared<CWLSurfaceResource>(makeShared<CWlSurface>(m_client, 6, m_nextID++));
        surface->m_self       = surface;
        surface->m_stateQueue = CSurfaceStateQueue{surface};
        return surface;
    }

    SP<CWLSurfaceResource> mappedSurface() {
        auto surf = surface();
        surf->map();
        return surf;
    }

    SP<Seat::CSeatGrab> keyboardGrab(SP<CWLSurfaceResource> surf) {
        auto grab        = makeShared<Seat::CSeatGrab>();
        grab->m_keyboard = true;
        grab->add(surf);
        return grab;
    }

    SP<CHyprlandFocusGrabV1> grabResource() {
        return makeShared<CHyprlandFocusGrabV1>(m_client, 1, m_nextID++);
    }

    SP<CInputMethodV2> bindIME() {
        auto ime = makeShared<CInputMethodV2>(makeShared<CZwpInputMethodV2>(m_client, 1, m_nextID++));
        m_imes.emplace_back(ime);
        PROTO::ime->m_events.newIME.emit(ime);
        return ime;
    }

    SP<CTextInputV3> bindTextInputV3() {
        auto ti = makeShared<CTextInputV3>(makeShared<CZwpTextInputV3>(m_client, 1, m_nextID++));
        m_textInputs.emplace_back(ti);
        PROTO::textInputV3->m_events.newTextInput.emit(ti);
        return ti;
    }

    void drainClientSocket() {
        wl_display_flush_clients(m_display.get());
        std::array<char, 256> buf = {};
        while (recv(m_socket.get(), buf.data(), buf.size(), MSG_DONTWAIT) > 0) {
            ;
        }
    }

    bool hasPendingClientData() {
        wl_display_flush_clients(m_display.get());
        char          byte = 0;
        const ssize_t N    = recv(m_socket.get(), &byte, 1, MSG_DONTWAIT | MSG_PEEK);
        if (N > 0)
            return true;
        EXPECT_EQ(N, -1);
        EXPECT_TRUE(errno == EAGAIN || errno == EWOULDBLOCK);
        return false;
    }

  private:
    std::unique_ptr<wl_display, decltype(&wl_display_destroy)> m_display{nullptr, wl_display_destroy};
    CFileDescriptor                                            m_socket;
    wl_client*                                                 m_client = nullptr;
    uint32_t                                                   m_nextID = 2;
    SP<CTestFocusGrabKeyboard>                                 m_keyboard;
    std::vector<SP<CInputMethodV2>>                            m_imes;
    std::vector<SP<CTextInputV3>>                              m_textInputs;
    bool                                                       m_installedGlobals = false;

    UP<Core::CCompositor>                                      m_previousCompositor;
    UP<EventLoop::CEventLoopManager>                           m_previousEventLoop;
    UP<Event::CEventBus>                                       m_previousEventBus;
    UP<CPresentationProtocol>                                  m_previousPresentation;
    UP<CWLSeatProtocol>                                        m_previousSeatProtocol;
    UP<CCursorShapeProtocol>                                   m_previousCursorShape;
    UP<CIdleInhibitProtocol>                                   m_previousIdleInhibit;
    UP<CVirtualKeyboardProtocol>                               m_previousVirtualKeyboard;
    UP<CVirtualPointerProtocol>                                m_previousVirtualPointer;
    UP<CTextInputV1Protocol>                                   m_previousTextInputV1;
    UP<CTextInputV3Protocol>                                   m_previousTextInputV3;
    UP<CInputMethodV2Protocol>                                 m_previousIME;
    UP<CLockNotifyProtocol>                                    m_previousLockNotify;
    UP<CSessionLockProtocol>                                   m_previousSessionLockProtocol;
    UP<Seat::CSeatManager>                                     m_previousSeatManager;
    UP<SessionLock::CSessionLockManager>                       m_previousSessionLockManager;
    UP<Pointer::Cursor::CShapeOverrideController>              m_previousOverrideController;
    UP<Pointer::CPointerManager>                               m_previousPointerManager;
    UP<Input::CInputManager>                                   m_previousInput;
};

TEST_F(CFocusGrabFocusTest, MappedGrabFocusNotifiesKeyboardFocusAndTextInput) {
    bindIME();
    bindTextInputV3();
    const auto                          SURFACE = mappedSurface();

    std::vector<SP<CWLSurfaceResource>> focusEvents;
    auto listener = Event::bus()->m_events.input.keyboard.focus.listen([&focusEvents](SP<CWLSurfaceResource> surf) { focusEvents.emplace_back(surf); });

    Seat::mgr()->setGrab(keyboardGrab(SURFACE));

    ASSERT_EQ(focusEvents.size(), 1u);
    EXPECT_EQ(focusEvents.front(), SURFACE);
    EXPECT_EQ(Desktop::focusState()->surface(), SURFACE);
    EXPECT_EQ(Seat::mgr()->state().keyboardFocus.lock(), SURFACE);
    ASSERT_NE(Input::mgr()->m_relay.getFocusedTextInput(), nullptr);
    EXPECT_EQ(Input::mgr()->m_relay.getFocusedTextInput()->focusedSurface(), SURFACE);
}

TEST_F(CFocusGrabFocusTest, UnmappedGrabSurfaceEntersTextInputOnMap) {
    bindIME();
    bindTextInputV3();
    const auto PREVIOUS = mappedSurface();

    Desktop::focusState()->rawSurfaceFocus(PREVIOUS);
    ASSERT_NE(Input::mgr()->m_relay.getFocusedTextInput(), nullptr);
    EXPECT_EQ(Input::mgr()->m_relay.getFocusedTextInput()->focusedSurface(), PREVIOUS);

    const auto PENDING = surface();
    auto       grab    = keyboardGrab(PENDING);
    grab->add(PREVIOUS);
    Seat::mgr()->setGrab(grab);

    EXPECT_EQ(Desktop::focusState()->surface(), PENDING);
    EXPECT_EQ(Seat::mgr()->state().keyboardFocus.lock(), PENDING);
    EXPECT_EQ(Input::mgr()->m_relay.getFocusedTextInput(), nullptr);

    PENDING->map();

    ASSERT_NE(Input::mgr()->m_relay.getFocusedTextInput(), nullptr);
    EXPECT_EQ(Input::mgr()->m_relay.getFocusedTextInput()->focusedSurface(), PENDING);
}

TEST_F(CFocusGrabFocusTest, StaleUnmappedSurfaceDoesNotEnterTextInputAfterFocusChanges) {
    bindIME();
    bindTextInputV3();
    const auto PENDING = surface();
    const auto OTHER   = mappedSurface();

    auto       grab = keyboardGrab(PENDING);
    grab->add(OTHER);
    Seat::mgr()->setGrab(grab);
    ASSERT_EQ(Seat::mgr()->state().keyboardFocus.lock(), PENDING);

    Desktop::focusState()->rawSurfaceFocus(OTHER);
    ASSERT_NE(Input::mgr()->m_relay.getFocusedTextInput(), nullptr);
    ASSERT_EQ(Input::mgr()->m_relay.getFocusedTextInput()->focusedSurface(), OTHER);

    PENDING->map();

    ASSERT_NE(Input::mgr()->m_relay.getFocusedTextInput(), nullptr);
    EXPECT_EQ(Input::mgr()->m_relay.getFocusedTextInput()->focusedSurface(), OTHER);
}

TEST_F(CFocusGrabFocusTest, NewIMEEntersFocusedSurfaceOnceMapped) {
    bindTextInputV3();
    const auto PENDING = surface();
    Seat::mgr()->setGrab(keyboardGrab(PENDING));
    ASSERT_EQ(Desktop::focusState()->surface(), PENDING);

    bindIME();
    EXPECT_EQ(Input::mgr()->m_relay.getFocusedTextInput(), nullptr);

    PENDING->map();

    ASSERT_NE(Input::mgr()->m_relay.getFocusedTextInput(), nullptr);
    EXPECT_EQ(Input::mgr()->m_relay.getFocusedTextInput()->focusedSurface(), PENDING);
}

TEST_F(CFocusGrabFocusTest, RejectedGrabPreservesLockedKeyboardFocus) {
    bindIME();
    bindTextInputV3();
    const auto LOCK = mappedSurface();
    Desktop::focusState()->rawSurfaceFocus(LOCK);
    PROTO::sessionLock->forceLock();
    ASSERT_EQ(Seat::mgr()->state().keyboardFocus.lock(), LOCK);

    CFocusGrab grab{grabResource()};
    ASSERT_TRUE(grab.good());
    grab.start();

    EXPECT_FALSE(Seat::mgr()->m_seatGrab);
    EXPECT_EQ(Desktop::focusState()->surface(), LOCK);
    EXPECT_EQ(Seat::mgr()->state().keyboardFocus.lock(), LOCK);
    ASSERT_NE(Input::mgr()->m_relay.getFocusedTextInput(), nullptr);
    EXPECT_EQ(Input::mgr()->m_relay.getFocusedTextInput()->focusedSurface(), LOCK);
}

TEST_F(CFocusGrabFocusTest, ClearedFocusSurfaceDoesNotEnterTextInputOnMap) {
    bindIME();
    bindTextInputV3();
    const auto PENDING = surface();
    Seat::mgr()->setGrab(keyboardGrab(PENDING));
    ASSERT_EQ(Desktop::focusState()->surface(), PENDING);

    Desktop::focusState()->resetSurfaceFocus();
    drainClientSocket();

    PENDING->map();

    EXPECT_FALSE(hasPendingClientData());
}

TEST_F(CFocusGrabFocusTest, IMEReconnectReentersFocusedSurfaceOnMap) {
    bindTextInputV3();
    auto       ime     = bindIME();
    const auto PENDING = surface();
    Seat::mgr()->setGrab(keyboardGrab(PENDING));
    ASSERT_EQ(Desktop::focusState()->surface(), PENDING);

    ime->m_events.destroy.emit();
    EXPECT_EQ(Input::mgr()->m_relay.getFocusedTextInput(), nullptr);

    bindIME();
    EXPECT_EQ(Input::mgr()->m_relay.getFocusedTextInput(), nullptr);

    PENDING->map();

    ASSERT_NE(Input::mgr()->m_relay.getFocusedTextInput(), nullptr);
    EXPECT_EQ(Input::mgr()->m_relay.getFocusedTextInput()->focusedSurface(), PENDING);
}
