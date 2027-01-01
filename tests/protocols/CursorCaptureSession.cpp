#include <Compositor.hpp>
#include <desktop/view/WLSurface.hpp>
#include <event/EventBus.hpp>
#include <eventLoop/EventLoopManager.hpp>
#include <pointer/PointerManager.hpp>
#include <pointer/cursor/CursorManager.hpp>
#include <protocols/PresentationTime.hpp>
#include <protocols/core/Compositor.hpp>
#include <protocols/core/Seat.hpp>
#include <screenshare/ScreenshareManager.hpp>
#include <seat/SeatManager.hpp>
#include <state/MonitorState.hpp>

#include <drm_fourcc.h>
#include <gtest/gtest.h>
#include <array>
#include <cstdint>
#include <memory>
#include <sys/socket.h>
#include <vector>

using namespace Hyprutils::OS;

class CCursorCaptureTestTexture : public Render::ITexture {
  public:
    CCursorCaptureTestTexture(const Vector2D& size, uint32_t drmFormat) {
        m_size      = size;
        m_drmFormat = drmFormat;
    }
    bool ok() override {
        return true;
    }
    void setTexParameter(GLenum, GLint) override {
        ADD_FAILURE();
    }
    void allocate(const Vector2D&, uint32_t) override {
        ADD_FAILURE();
    }
    void update(uint32_t, uint8_t*, uint32_t, const CRegion&) override {
        ADD_FAILURE();
    }
};

class CCursorCaptureTestDMABuffer : public IHLBuffer {
  public:
    CCursorCaptureTestDMABuffer(const Vector2D& size_, uint32_t format) : m_format(format) {
        size = size_;
    }
    Aquamarine::eBufferCapability caps() override {
        return Aquamarine::BUFFER_CAPABILITY_NONE;
    }
    Aquamarine::eBufferType type() override {
        return Aquamarine::BUFFER_TYPE_DMABUF;
    }
    void update(const CRegion&) override {
        ADD_FAILURE();
    }
    bool isSynchronous() override {
        return false;
    }
    bool good() override {
        return true;
    }
    void sendRelease() override {
        ;
    }
    Aquamarine::SDMABUFAttrs dmabuf() override {
        Aquamarine::SDMABUFAttrs attrs;
        attrs.success = true;
        attrs.size    = size;
        attrs.format  = m_format;
        return attrs;
    }

    uint32_t m_format = DRM_FORMAT_INVALID;
};

class CCursorCaptureSessionTest : public ::testing::Test {
  protected:
    void SetUp() override {
        m_display.reset(wl_display_create());
        ASSERT_TRUE(m_display);
        std::array<int, 2> sockets = {-1, -1};
        ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets.data()), 0);
        CFileDescriptor server{sockets[0]};
        m_socket = CFileDescriptor{sockets[1]};
        m_client = wl_client_create(m_display.get(), server.get());
        ASSERT_NE(m_client, nullptr);
        server.take();

        m_previousCompositor     = std::move(Core::compositor());
        m_previousEventLoop      = std::move(EventLoop::mgr());
        m_previousMonitorState   = std::move(State::monitorState());
        m_previousEventBus       = std::move(Event::bus());
        m_previousPresentation   = std::move(PROTO::presentation);
        m_previousCoreCompositor = std::move(PROTO::compositor);
        m_previousSeat           = std::move(PROTO::seat);
        m_previousSeatMgr        = std::move(Seat::mgr());
        m_previousPointerMgr     = std::move(Pointer::mgr());
        m_previousScreenshare    = std::move(Screenshare::mgr());

        Core::compositor()                = makeUnique<Core::CCompositor>(true);
        Core::compositor()->m_wlDisplay   = m_display.get();
        Core::compositor()->m_wlEventLoop = wl_display_get_event_loop(m_display.get());
        EventLoop::mgr()                  = makeUnique<EventLoop::CEventLoopManager>(m_display.get(), wl_display_get_event_loop(m_display.get()));
        Event::bus()                      = makeUnique<Event::CEventBus>();
        State::monitorState()             = makeUnique<State::CMonitorStateTracker>();
        PROTO::presentation               = makeUnique<CPresentationProtocol>(&wp_presentation_interface, 2, "cursor-test-presentation");
        PROTO::compositor                 = makeUnique<CWLCompositorProtocol>(&wl_compositor_interface, 6, "cursor-test-compositor");
        PROTO::seat                       = makeUnique<CWLSeatProtocol>(&wl_seat_interface, 9, "cursor-test-seat");
        Seat::mgr()                       = makeUnique<Seat::CSeatManager>();
        Pointer::mgr()                    = makeUnique<Pointer::CPointerManager>();
        Screenshare::mgr()                = makeUnique<Screenshare::CScreenshareManager>();

        m_seatResource                  = makeShared<CWLSeatResource>(makeShared<CWlSeat>(m_client, 9, 1));
        m_seatResource->m_self          = m_seatResource;
        m_pointerResource               = makeShared<CWLPointerResource>(makeShared<CWlPointer>(m_client, 9, 2), m_seatResource);
        m_surfaceResource               = makeShared<CWLSurfaceResource>(makeShared<CWlSurface>(m_client, 6, 3));
        m_surfaceResource->m_self       = m_surfaceResource;
        m_surfaceResource->m_stateQueue = CSurfaceStateQueue{m_surfaceResource};
        m_surfaceResource->m_role       = makeShared<CCursorSurfaceRole>();
    }

    void TearDown() override {
        m_surface.reset();
        m_surfaceResource.reset();
        m_pointerResource.reset();
        m_seatResource.reset();

        Screenshare::mgr()    = std::move(m_previousScreenshare);
        Pointer::mgr()        = std::move(m_previousPointerMgr);
        Seat::mgr()           = std::move(m_previousSeatMgr);
        PROTO::seat           = std::move(m_previousSeat);
        PROTO::compositor     = std::move(m_previousCoreCompositor);
        PROTO::presentation   = std::move(m_previousPresentation);
        Event::bus()          = std::move(m_previousEventBus);
        State::monitorState() = std::move(m_previousMonitorState);
        EventLoop::mgr()      = std::move(m_previousEventLoop);
        Core::compositor()    = std::move(m_previousCompositor);

        if (m_display)
            wl_display_destroy_clients(m_display.get());
        m_client = nullptr;
        m_socket.reset();
        m_display.reset();
    }

    SP<Desktop::View::CWLSurface> makeCursorSurface(const Vector2D& size, uint32_t texFormat, SP<IHLBuffer> buffer = nullptr) {
        m_surfaceResource->m_current.buffer     = CHLBufferReference{buffer};
        m_surfaceResource->m_current.bufferSize = size;
        m_surfaceResource->m_current.size       = size;
        m_surfaceResource->m_current.scale      = 1;
        m_surfaceResource->m_current.texture    = makeShared<CCursorCaptureTestTexture>(size, texFormat);

        auto surf = Desktop::View::CWLSurface::create();
        surf->assign(m_surfaceResource);
        m_surface = surf;
        return surf;
    }

    std::unique_ptr<wl_display, decltype(&wl_display_destroy)> m_display{nullptr, wl_display_destroy};
    CFileDescriptor                                            m_socket;
    wl_client*                                                 m_client = nullptr;
    SP<CWLSeatResource>                                        m_seatResource;
    SP<CWLPointerResource>                                     m_pointerResource;
    SP<CWLSurfaceResource>                                     m_surfaceResource;
    SP<Desktop::View::CWLSurface>                              m_surface;

    UP<Core::CCompositor>                                      m_previousCompositor;
    UP<EventLoop::CEventLoopManager>                           m_previousEventLoop;
    UP<State::CMonitorStateTracker>                            m_previousMonitorState;
    UP<Event::CEventBus>                                       m_previousEventBus;
    UP<CPresentationProtocol>                                  m_previousPresentation;
    UP<CWLCompositorProtocol>                                  m_previousCoreCompositor;
    UP<CWLSeatProtocol>                                        m_previousSeat;
    UP<Seat::CSeatManager>                                     m_previousSeatMgr;
    UP<Pointer::CPointerManager>                               m_previousPointerMgr;
    UP<Screenshare::CScreenshareManager>                       m_previousScreenshare;
};

TEST_F(CCursorCaptureSessionTest, HiddenCursorGetsValidPlaceholderConstraints) {
    Pointer::mgr()->resetCursorImage(false);

    auto session = Screenshare::mgr()->newCursorSession(m_client, m_pointerResource);
    ASSERT_TRUE(session);

    EXPECT_EQ(session->format(), DRM_FORMAT_ARGB8888);
    EXPECT_EQ(session->bufferSize(), (Vector2D{1, 1}));
    EXPECT_EQ(session->hotspot(), (Vector2D{0, 0}));
}

TEST_F(CCursorCaptureSessionTest, ThemedCursorUsesShmBufferConstraintsAndPreservesOnHide) {
    std::vector<uint8_t> pixels(16 * 20 * 4, 0xFF);
    auto                 cursorBuf = makeShared<Pointer::Cursor::CCursorBuffer>(pixels.data(), Vector2D{16, 20}, Vector2D{3, 5});
    Pointer::mgr()->setCursorBuffer(cursorBuf, {3, 5}, 1.F);

    auto session = Screenshare::mgr()->newCursorSession(m_client, m_pointerResource);
    ASSERT_TRUE(session);
    EXPECT_EQ(session->format(), DRM_FORMAT_ARGB8888);
    EXPECT_EQ(session->bufferSize(), (Vector2D{16, 20}));
    EXPECT_EQ(session->hotspot(), (Vector2D{3, 5}));

    Pointer::mgr()->resetCursorImage(false);
    Pointer::mgr()->m_events.cursorChanged.emit();
    EXPECT_EQ(session->format(), DRM_FORMAT_ARGB8888);
    EXPECT_EQ(session->bufferSize(), (Vector2D{16, 20}));
}

TEST_F(CCursorCaptureSessionTest, ShmClientCursorSurfaceUsesTextureFormatAfterBufferRelease) {
    // SHM cursor buffers are dropped on commit; only m_current.texture remains.
    auto surf = makeCursorSurface({24, 24}, DRM_FORMAT_XRGB8888, nullptr);
    Pointer::mgr()->setCursorSurface(surf, {4, 6});

    auto session = Screenshare::mgr()->newCursorSession(m_client, m_pointerResource);
    ASSERT_TRUE(session);
    EXPECT_EQ(session->format(), DRM_FORMAT_ARGB8888);
    EXPECT_EQ(session->bufferSize(), (Vector2D{24, 24}));
    EXPECT_EQ(session->hotspot(), (Vector2D{4, 6}));
}

TEST_F(CCursorCaptureSessionTest, DmabufClientCursorSurfaceUsesBufferFormatAndFallsBackIfUnsupported) {
    auto dmaBuf = makeShared<CCursorCaptureTestDMABuffer>(Vector2D{32, 32}, DRM_FORMAT_XBGR8888);
    auto surf   = makeCursorSurface({32, 32}, DRM_FORMAT_INVALID, dmaBuf);
    Pointer::mgr()->setCursorSurface(surf, {8, 9});

    auto session = Screenshare::mgr()->newCursorSession(m_client, m_pointerResource);
    ASSERT_TRUE(session);
    EXPECT_EQ(session->format(), DRM_FORMAT_ABGR8888);
    EXPECT_EQ(session->bufferSize(), (Vector2D{32, 32}));
    EXPECT_EQ(session->hotspot(), (Vector2D{8, 9}));

    auto yuvBuf                             = makeShared<CCursorCaptureTestDMABuffer>(Vector2D{16, 16}, DRM_FORMAT_NV12);
    m_surfaceResource->m_current.buffer     = CHLBufferReference{yuvBuf};
    m_surfaceResource->m_current.bufferSize = {16, 16};
    m_surfaceResource->m_current.size       = {16, 16};
    m_surfaceResource->m_current.texture    = makeShared<CCursorCaptureTestTexture>(Vector2D{16, 16}, DRM_FORMAT_INVALID);
    m_surfaceResource->m_events.commit.emit();
    EXPECT_EQ(session->format(), DRM_FORMAT_ARGB8888);
    EXPECT_EQ(session->bufferSize(), (Vector2D{16, 16}));
}

TEST_F(CCursorCaptureSessionTest, PointerDestroyEmitsStopped) {
    auto session = Screenshare::mgr()->newCursorSession(m_client, m_pointerResource);
    ASSERT_TRUE(session);

    int  stopped  = 0;
    auto listener = session->m_events.stopped.listen([&] { ++stopped; });
    m_pointerResource.reset();
    EXPECT_EQ(stopped, 1);
}
