#include <Compositor.hpp>
#include <animation/AnimationManager.hpp>
#include <config/ConfigValue.hpp>
#include <config/lua/ConfigManager.hpp>
#include <config/shared/animation/AnimationTree.hpp>
#include <config/shared/inotify/ConfigWatcher.hpp>
#include <config/supplementary/jeremy/Jeremy.hpp>
#include <desktop/view/Subsurface.hpp>
#include <desktop/view/View.hpp>
#include <desktop/view/WLSurface.hpp>
#include <desktop/view/window/Window.hpp>
#include <desktop/view/window/WindowBackend.hpp>
#include <event/EventBus.hpp>
#include <eventLoop/EventLoopManager.hpp>
#include <output/Monitor.hpp>
#include <protocols/FractionalScale.hpp>
#include <protocols/HyprlandSurface.hpp>
#include <protocols/PresentationTime.hpp>
#include <protocols/Viewporter.hpp>
#include <protocols/core/Compositor.hpp>
#include <protocols/core/Subcompositor.hpp>
#include <render/Texture.hpp>
#include <state/MonitorState.hpp>
#include <workspace/HLWorkspace.hpp>

#include <array>
#include <gtest/gtest.h>
#include <initializer_list>
#include <memory>
#include <sys/socket.h>

using namespace Hyprutils::OS;

static bool& hlSurfTestWindowMapped(PHLWINDOW window);

template <bool Desktop::View::CWindow::* Mapped>
struct SHlSurfTestWindowMappedAccess {
    friend bool& hlSurfTestWindowMapped(PHLWINDOW window) {
        return window.get()->*Mapped;
    }
};

template struct SHlSurfTestWindowMappedAccess<&Desktop::View::CWindow::m_isMapped>;

class CHlSurfTestWorkspace : public Workspace::CHLWorkspace {
  public:
    explicit CHlSurfTestWorkspace(PHLMONITOR monitor) : CHLWorkspace(Workspace::SWorkspaceNumberedID{1}, monitor, "1", "1", Workspace::eWorkspaceType::NORMAL) {
        ;
    }
};

class CHlSurfTestWindowBackend : public Desktop::View::IWindowBackend {
  public:
    CHlSurfTestWindowBackend(SP<CWLSurfaceResource> surface, const Vector2D& reportedSize) : m_surface(surface), m_reportedSize(reportedSize) {
        ;
    }

    bool valid() const override {
        return true;
    }
    bool isMapped() const override {
        return true;
    }
    Desktop::View::eBackendType type() const override {
        return Desktop::View::eBackendType::WINDOW_BACKEND_WAYLAND;
    }
    pid_t pid() const override {
        return -1;
    }
    SP<CWLSurfaceResource> surface() const override {
        return m_surface.lock();
    }
    PHLWINDOW parent() const override {
        return nullptr;
    }
    Desktop::View::SBackendClientID clientID() const override {
        return {};
    }
    bool initialCommit() const override {
        return false;
    }
    Desktop::View::SClientGeometry geometry() const override {
        return {};
    }
    Desktop::View::SGeometryHints geometryHints(Desktop::View::eBackendState) const override {
        return {};
    }
    Desktop::View::SBackendMetadata metadata() const override {
        return {};
    }
    Desktop::View::SBackendTraits traits() const override {
        return {};
    }
    double surfaceScale() const override {
        return 1.0;
    }
    Vector2D reportedSize() const override {
        return m_reportedSize;
    }
    CBox clientToLogical(const CBox& box, PHLMONITOR) const override {
        return box;
    }
    CBox logicalToClient(const CBox& box, PHLMONITOR) const override {
        return box;
    }
    Vector2D surfaceLocalToBuffer(const Vector2D& local) const override {
        return local;
    }
    Vector2D bufferToSurfaceLocal(const Vector2D& buffer) const override {
        return buffer;
    }
    Vector2D globalToBuffer(const Vector2D& pos, const Vector2D& origin) const override {
        return pos - origin;
    }
    void configure(const CBox&, PHLMONITOR, bool) override {
        ;
    }
    void acknowledgeConfigure(const CBox&) override {
        ;
    }
    void setActive(bool) override {
        ;
    }
    void setFullscreen(bool) override {
        ;
    }
    void setMaximized(bool) override {
        ;
    }
    void setResizing(bool) override {
        ;
    }
    bool setSuspended(bool) override {
        return false;
    }
    void setMinimized(bool) override {
        ;
    }
    void restackToTop() override {
        ;
    }
    void close() override {
        ;
    }
    void ping() override {
        ;
    }

  protected:
    void attach(PHLWINDOWREF) override {
        ;
    }

  private:
    WP<CWLSurfaceResource> m_surface;
    Vector2D               m_reportedSize;
};

class CHyprlandSurfaceTestOutput : public Aquamarine::IOutput {
  public:
    bool commit() override {
        ADD_FAILURE() << "Unexpected output commit";
        return false;
    }
    bool test() override {
        ADD_FAILURE() << "Unexpected output test";
        return false;
    }
    SP<Aquamarine::IBackendImplementation> getBackend() override {
        return nullptr;
    }
    std::vector<SDRMFormat> getRenderFormats() override {
        return {};
    }
    bool pendingPageFlip() override {
        return false;
    }
    bool pendingIdleFrame() override {
        return false;
    }
};

class CHyprlandSurfaceTestTexture : public Render::ITexture {
  public:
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

class CHyprlandSurfaceTestBuffer : public IHLBuffer {
  public:
    Aquamarine::eBufferCapability caps() override {
        return Aquamarine::BUFFER_CAPABILITY_NONE;
    }
    Aquamarine::eBufferType type() override {
        return Aquamarine::BUFFER_TYPE_MISC;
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
};

class CHyprlandSurfaceTestView : public Desktop::View::IView {
  public:
    CHyprlandSurfaceTestView(SP<Desktop::View::CWLSurface> wlSurface, const CBox& box) : IView(wlSurface), m_box(box) {
        ;
    }

    static SP<CHyprlandSurfaceTestView> create(SP<Desktop::View::CWLSurface> wlSurface, const CBox& box) {
        auto p = makeShared<CHyprlandSurfaceTestView>(wlSurface, box);
        p->initView(p, Desktop::View::VIEW_TYPE_LAYER_SURFACE);
        return p;
    }

    Desktop::View::eViewType type() const override {
        return Desktop::View::VIEW_TYPE_LAYER_SURFACE;
    }
    bool mapped() const override {
        return true;
    }
    bool desktopComponent() const override {
        return true;
    }
    std::optional<CBox> logicalBox() const override {
        return m_box;
    }
    std::optional<CBox> surfaceLogicalBox() const override {
        return m_box;
    }
    bool cantLockCursor() const override {
        return false;
    }
    bool focusAvailable() const override {
        return true;
    }

    CBox m_box;
};

class CHyprlandSurfaceTest : public ::testing::Test {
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

        m_previousCompositor     = std::move(Core::compositor());
        m_previousEventLoop      = std::move(EventLoop::mgr());
        m_previousMonitorState   = std::move(State::monitorState());
        m_previousEventBus       = std::move(Event::bus());
        m_previousConfig         = std::move(Config::mgr());
        m_previousWatcher        = std::move(Config::watcher());
        m_previousAnimations     = std::move(Animation::mgr());
        m_previousTree           = std::move(Config::animationTree());
        m_previousPresentation   = std::move(PROTO::presentation);
        m_previousCoreCompositor = std::move(PROTO::compositor);
        m_previousSubcompositor  = std::move(PROTO::subcompositor);
        m_previousFractional     = std::move(PROTO::fractional);
        m_previousViewport       = std::move(PROTO::viewport);
        m_previousHyprSurface    = std::move(PROTO::hyprlandSurface);
        m_installedGlobals       = true;

        Event::bus()                             = makeUnique<Event::CEventBus>();
        State::monitorState()                    = makeUnique<State::CMonitorStateTracker>();
        Core::compositor()                       = makeUnique<Core::CCompositor>(true);
        Core::compositor()->m_wlDisplay          = m_display.get();
        Core::compositor()->m_wlEventLoop        = wl_display_get_event_loop(m_display.get());
        Core::compositor()->m_explicitConfigPath = "hyprland-surface-test.lua";
        Aquamarine::SBackendImplementationOptions backend;
        backend.backendType             = Aquamarine::AQ_BACKEND_NULL;
        Core::compositor()->m_aqBackend = Aquamarine::CBackend::create({backend}, Aquamarine::SBackendOptions{});
        ASSERT_TRUE(Core::compositor()->m_aqBackend);
        Core::compositor()->m_sessionActive = false;
        Config::Supplementary::Jeremy::flushCachedCfgPath();
        Config::watcher() = makeUnique<Config::CConfigWatcher>();
        Config::mgr()     = makeUnique<Config::Lua::CConfigManager>();
        CConfigValueBase::flushCaches();
        Animation::mgr()        = makeUnique<Animation::CHyprAnimationManager>();
        Config::animationTree() = makeUnique<Config::CAnimationTreeController>();
        EventLoop::mgr()        = makeUnique<EventLoop::CEventLoopManager>(m_display.get(), Core::compositor()->m_wlEventLoop);

        PROTO::presentation    = makeUnique<CPresentationProtocol>(&wp_presentation_interface, 2, "hl-surf-test");
        PROTO::compositor      = makeUnique<CWLCompositorProtocol>(&wl_compositor_interface, 6, "hl-surf-test-compositor");
        PROTO::subcompositor   = makeUnique<CWLSubcompositorProtocol>(&wl_subcompositor_interface, 1, "hl-surf-test-subcompositor");
        PROTO::fractional      = makeUnique<CFractionalScaleProtocol>(&wp_fractional_scale_manager_v1_interface, 1, "hl-surf-test-fractional");
        PROTO::viewport        = makeUnique<CViewporterProtocol>(&wp_viewporter_interface, 1, "hl-surf-test-viewporter");
        PROTO::hyprlandSurface = makeUnique<CHyprlandSurfaceProtocol>(&hyprland_surface_manager_v1_interface, 2, "hl-surf-test-hl");

        m_monitor                    = makeShared<Monitor::CMonitor>(makeShared<CHyprlandSurfaceTestOutput>());
        m_monitor->m_self            = m_monitor;
        m_monitor->m_position        = {0, 0};
        m_monitor->m_size            = {1920, 1080};
        m_monitor->m_pixelSize       = {1920, 1080};
        m_monitor->m_transformedSize = {1920, 1080};
        m_monitor->m_scale           = 1.F;
        m_monitor->m_damage.setSize(m_monitor->m_transformedSize);
        m_monitor->m_damage.rotate();
        Event::bus()->m_events.monitor.added.emit(m_monitor);

        m_compositorId = m_nextID++;
        PROTO::compositor->bindManager(m_client, nullptr, 6, m_compositorId);
        m_viewporterId = m_nextID++;
        PROTO::viewport->bindManager(m_client, nullptr, 1, m_viewporterId);
        m_hlManagerId = m_nextID++;
        PROTO::hyprlandSurface->bindManager(m_client, nullptr, 2, m_hlManagerId);
    }

    void TearDown() override {
        m_window.reset();
        m_view.reset();
        m_hlSurface.reset();
        m_buffers.clear();
        m_monitor.reset();
        if (m_display)
            wl_display_destroy_clients(m_display.get());
        if (!m_installedGlobals)
            return;

        PROTO::hyprlandSurface  = std::move(m_previousHyprSurface);
        PROTO::viewport         = std::move(m_previousViewport);
        PROTO::subcompositor    = std::move(m_previousSubcompositor);
        PROTO::compositor       = std::move(m_previousCoreCompositor);
        PROTO::fractional       = std::move(m_previousFractional);
        PROTO::presentation     = std::move(m_previousPresentation);
        EventLoop::mgr()        = std::move(m_previousEventLoop);
        Animation::mgr()        = std::move(m_previousAnimations);
        Config::animationTree() = std::move(m_previousTree);
        Config::mgr()           = std::move(m_previousConfig);
        Config::watcher()       = std::move(m_previousWatcher);
        if (Config::mgr())
            CConfigValueBase::flushCaches();
        Core::compositor()    = std::move(m_previousCompositor);
        State::monitorState() = std::move(m_previousMonitorState);
        Event::bus()          = std::move(m_previousEventBus);
        Config::Supplementary::Jeremy::flushCachedCfgPath();
    }

    void request(uint32_t id, uint32_t opcode, std::initializer_list<uint32_t> args = {}) {
        std::vector<uint32_t> message = {
            id,
            sc<uint32_t>((args.size() + 2) * sizeof(uint32_t) << 16) | opcode,
        };
        message.insert(message.end(), args);
        const auto size = message.size() * sizeof(uint32_t);
        ASSERT_EQ(send(m_socket.get(), message.data(), size, MSG_NOSIGNAL), sc<ssize_t>(size));
        ASSERT_EQ(wl_event_loop_dispatch(wl_display_get_event_loop(m_display.get()), 0), 0);
    }

    uint32_t createSurface(const CBox& box = {50, 100, 400, 300}, int32_t bufferScale = 1) {
        const uint32_t         surfId = m_nextID++;
        SP<CWLSurfaceResource> surf;
        auto                   newSurfListener = PROTO::compositor->m_events.newSurface.listen([&](SP<CWLSurfaceResource> s) { surf = s; });
        request(m_compositorId, 0, {surfId}); // wl_compositor.create_surface
        EXPECT_TRUE(surf);
        m_hlSurface = Desktop::View::CWLSurface::create();
        m_view      = CHyprlandSurfaceTestView::create(m_hlSurface, box);
        m_hlSurface->assign(surf, m_view);
        auto buffer                  = makeShared<CHyprlandSurfaceTestBuffer>();
        auto wire                    = makeShared<CWlBuffer>(m_client, 1, m_nextID++);
        buffer->m_resource           = CWLBufferResource::create(wire);
        buffer->m_resource->m_buffer = buffer;
        buffer->size                 = box.size() * bufferScale;
        buffer->m_texture            = makeShared<CHyprlandSurfaceTestTexture>();
        m_buffers.emplace_back(buffer);

        request(surfId, 1, {wl_resource_get_id(buffer->m_resource->getResource()), 0, 0}); // wl_surface.attach
        if (bufferScale != 1)
            request(surfId, 8, {sc<uint32_t>(bufferScale)}); // wl_surface.set_buffer_scale
        request(surfId, 6);                                  // wl_surface.commit
        surf->map();
        m_monitor->m_damage.rotate();
        return surfId;
    }

    uint32_t createWindowSurface(const CBox& windowBox, const Vector2D& bufferSize, const Vector2D& reportedSize, int32_t bufferScale = 1) {
        const uint32_t         surfId = m_nextID++;
        SP<CWLSurfaceResource> surf;
        auto                   newSurfListener = PROTO::compositor->m_events.newSurface.listen([&](SP<CWLSurfaceResource> s) { surf = s; });
        request(m_compositorId, 0, {surfId}); // wl_compositor.create_surface
        EXPECT_TRUE(surf);

        m_window            = Desktop::View::CWindow::create(makeUnique<CHlSurfTestWindowBackend>(surf, reportedSize));
        m_window->m_monitor = m_monitor;
        m_window->positionAnimation()->setValueAndWarp(windowBox.pos());
        m_window->sizeAnimation()->setValueAndWarp(windowBox.size());
        hlSurfTestWindowMapped(m_window) = true;
        m_hlSurface                      = m_window->wlSurface();

        auto buffer                  = makeShared<CHyprlandSurfaceTestBuffer>();
        auto wire                    = makeShared<CWlBuffer>(m_client, 1, m_nextID++);
        buffer->m_resource           = CWLBufferResource::create(wire);
        buffer->m_resource->m_buffer = buffer;
        buffer->size                 = bufferSize;
        buffer->m_texture            = makeShared<CHyprlandSurfaceTestTexture>();
        m_buffers.emplace_back(buffer);

        request(surfId, 1, {wl_resource_get_id(buffer->m_resource->getResource()), 0, 0}); // wl_surface.attach
        if (bufferScale != 1)
            request(surfId, 8, {sc<uint32_t>(bufferScale)}); // wl_surface.set_buffer_scale
        request(surfId, 6);                                  // wl_surface.commit
        surf->map();
        m_monitor->m_damage.rotate();
        return surfId;
    }

    uint32_t createRegion(const std::vector<CBox>& rects) {
        const uint32_t regionId = m_nextID++;
        request(m_compositorId, 1, {regionId}); // wl_compositor.create_region
        for (const auto& r : rects) {
            request(regionId, 1, {sc<uint32_t>(sc<int32_t>(r.x)), sc<uint32_t>(sc<int32_t>(r.y)), sc<uint32_t>(sc<int32_t>(r.w)), sc<uint32_t>(sc<int32_t>(r.h))}); // wl_region.add
        }
        return regionId;
    }

    uint32_t getHyprlandSurface(uint32_t surfId) {
        const uint32_t hlId = m_nextID++;
        request(m_hlManagerId, 0, {hlId, surfId}); // hyprland_surface_manager_v1.get_hyprland_surface
        return hlId;
    }

    void setOpacity(uint32_t hlId, double opacity) {
        request(hlId, 0, {sc<uint32_t>(wl_fixed_from_double(opacity))}); // hyprland_surface_v1.set_opacity
    }

    void destroyHyprlandSurface(uint32_t hlId) {
        request(hlId, 1); // hyprland_surface_v1.destroy
    }

    void setVisibleRegion(uint32_t hlId, uint32_t regionId) {
        request(hlId, 2, {regionId}); // hyprland_surface_v1.set_visible_region
    }

    uint32_t getViewport(uint32_t surfId) {
        const uint32_t viewportId = m_nextID++;
        request(m_viewporterId, 1, {viewportId, surfId}); // wp_viewporter.get_viewport
        return viewportId;
    }

    void setViewportSource(uint32_t viewportId, double x, double y, double width, double height) {
        request(viewportId, 1,
                {sc<uint32_t>(wl_fixed_from_double(x)), sc<uint32_t>(wl_fixed_from_double(y)), sc<uint32_t>(wl_fixed_from_double(width)),
                 sc<uint32_t>(wl_fixed_from_double(height))}); // wp_viewport.set_source
    }

    void setViewportDestination(uint32_t viewportId, int32_t width, int32_t height) {
        request(viewportId, 2, {sc<uint32_t>(width), sc<uint32_t>(height)}); // wp_viewport.set_destination
    }

    void damageSurface(uint32_t surfId, int32_t x, int32_t y, int32_t w, int32_t h) {
        request(surfId, 2, {sc<uint32_t>(x), sc<uint32_t>(y), sc<uint32_t>(w), sc<uint32_t>(h)}); // wl_surface.damage
    }

    void commit(uint32_t surfId) {
        request(surfId, 6); // wl_surface.commit
    }

    CRegion takeDamage() {
        CRegion damage = m_monitor->m_damage.getBufferDamage(1);
        m_monitor->m_damage.rotate();
        return damage;
    }

    wl_client*                    m_client       = nullptr;
    uint32_t                      m_nextID       = 2;
    uint32_t                      m_compositorId = 0;
    uint32_t                      m_viewporterId = 0;
    uint32_t                      m_hlManagerId  = 0;
    PHLMONITOR                    m_monitor;
    SP<Desktop::View::CWLSurface> m_hlSurface;
    SP<CHyprlandSurfaceTestView>  m_view;
    PHLWINDOW                     m_window;
    std::vector<SP<IHLBuffer>>    m_buffers;

  private:
    std::unique_ptr<wl_display, decltype(&wl_display_destroy)> m_display{nullptr, wl_display_destroy};
    CFileDescriptor                                            m_socket;
    bool                                                       m_installedGlobals = false;
    UP<Core::CCompositor>                                      m_previousCompositor;
    UP<EventLoop::CEventLoopManager>                           m_previousEventLoop;
    UP<State::CMonitorStateTracker>                            m_previousMonitorState;
    UP<Event::CEventBus>                                       m_previousEventBus;
    UP<Config::IConfigManager>                                 m_previousConfig;
    UP<Config::CConfigWatcher>                                 m_previousWatcher;
    UP<Animation::CHyprAnimationManager>                       m_previousAnimations;
    UP<Config::CAnimationTreeController>                       m_previousTree;
    UP<CPresentationProtocol>                                  m_previousPresentation;
    UP<CWLCompositorProtocol>                                  m_previousCoreCompositor;
    UP<CWLSubcompositorProtocol>                               m_previousSubcompositor;
    UP<CFractionalScaleProtocol>                               m_previousFractional;
    UP<CViewporterProtocol>                                    m_previousViewport;
    UP<CHyprlandSurfaceProtocol>                               m_previousHyprSurface;
};

TEST_F(CHyprlandSurfaceTest, VisibleRegionPartialDamageAndScaling) {
    const uint32_t surfId = createSurface({50, 100, 400, 300}, 2);
    const uint32_t hlId   = getHyprlandSurface(surfId);
    takeDamage();

    // Setting a visible region equal to the full buffer (which is equivalent to
    // the default empty visible region) must not damage anything.
    const uint32_t fullRegion = createRegion({{0, 0, 800, 600}});
    setVisibleRegion(hlId, fullRegion);
    commit(surfId);
    EXPECT_TRUE(takeDamage().empty());

    // Restricting visible region to the left half (buffer-local 400x600) must
    // damage only the hidden right half in logical coordinates: {250, 100, 200, 300}.
    const uint32_t leftRegion = createRegion({{0, 0, 400, 600}});
    setVisibleRegion(hlId, leftRegion);
    commit(surfId);
    EXPECT_TRUE(pixman_region32_equal(takeDamage().pixman(), CRegion{250, 100, 200, 300}.pixman()));

    // Committing unrelated surface damage with an unchanged visible region must
    // trigger the commit listener without adding visible-region damage.
    damageSurface(surfId, 10, 20, 30, 15);
    commit(surfId);
    EXPECT_TRUE(takeDamage().empty());

    // Re-setting an identical visible region must also short-circuit with zero damage.
    const uint32_t leftRegionCopy = createRegion({{0, 0, 400, 600}});
    setVisibleRegion(hlId, leftRegionCopy);
    commit(surfId);
    EXPECT_TRUE(takeDamage().empty());

    // Clearing visible region (nullptr = whole surface visible) must damage only
    // the newly visible right half: {250, 100, 200, 300}.
    setVisibleRegion(hlId, 0);
    commit(surfId);
    EXPECT_TRUE(pixman_region32_equal(takeDamage().pixman(), CRegion{250, 100, 200, 300}.pixman()));
}

TEST_F(CHyprlandSurfaceTest, UnrestrictedMaskTransitionsDamageOnlyChangedArea) {
    const uint32_t surfId = createSurface({50, 100, 400, 300}, 2);
    const uint32_t hlId   = getHyprlandSurface(surfId);
    takeDamage();

    // Direct transition from default empty (unrestricted) to restricted must
    // expand the old empty region to the full buffer and damage only the hidden
    // right half: {250, 100, 200, 300}.
    const uint32_t leftRegion = createRegion({{0, 0, 400, 600}});
    setVisibleRegion(hlId, leftRegion);
    commit(surfId);
    EXPECT_TRUE(pixman_region32_equal(takeDamage().pixman(), CRegion{250, 100, 200, 300}.pixman()));

    // Setting an explicit empty wl_region resets to unrestricted and must damage
    // only the newly visible right half.
    const uint32_t emptyRegion = createRegion({});
    setVisibleRegion(hlId, emptyRegion);
    commit(surfId);
    EXPECT_TRUE(m_hlSurface->m_visibleRegion.empty());
    EXPECT_TRUE(pixman_region32_equal(takeDamage().pixman(), CRegion{250, 100, 200, 300}.pixman()));
}

TEST_F(CHyprlandSurfaceTest, DisjointAndOutOfBoundsVisibleRegionTransitions) {
    const uint32_t surfId = createSurface({50, 100, 400, 300}, 2);
    const uint32_t hlId   = getHyprlandSurface(surfId);
    takeDamage();

    // Start restricted to a small top-left box {0, 0, 200, 200} (logical {0, 0, 100, 100}).
    const uint32_t region1 = createRegion({{0, 0, 200, 200}});
    setVisibleRegion(hlId, region1);
    commit(surfId);
    takeDamage();

    // Switch to a completely disjoint region {400, 200, 200, 200}: with the
    // renderer's 1px mask expansion before scaling by 0.5, the old mask covers
    // logical {0, 0, 101, 101} and the new mask covers logical {199, 99, 102, 102},
    // while the untouched gap stays undamaged.
    const uint32_t region2 = createRegion({{400, 200, 200, 200}});
    setVisibleRegion(hlId, region2);
    commit(surfId);
    CRegion expectedDisjoint{50, 100, 101, 101};
    expectedDisjoint.add(CBox{249, 199, 102, 102});
    EXPECT_TRUE(pixman_region32_equal(takeDamage().pixman(), expectedDisjoint.pixman()));

    // Reset to unrestricted, then switch to a region completely disjoint from the
    // 800x600 buffer (including touching the far edge at x=800): clipped to empty
    // before expansion, hiding the entire surface and damaging the full surface.
    setVisibleRegion(hlId, 0);
    commit(surfId);
    takeDamage();

    const uint32_t outside1 = createRegion({{800, 0, 100, 100}});
    setVisibleRegion(hlId, outside1);
    commit(surfId);
    EXPECT_TRUE(pixman_region32_equal(takeDamage().pixman(), CRegion{50, 100, 400, 300}.pixman()));

    // Switching between two regions both disjoint from the buffer must clip to
    // empty damage (neither is expanded into the buffer).
    const uint32_t outside2 = createRegion({{1000, 1000, 50, 50}});
    setVisibleRegion(hlId, outside2);
    commit(surfId);
    EXPECT_TRUE(takeDamage().empty());

    // Transitioning from an out-of-bounds mask to the left half must damage only
    // the newly visible left half (expanded by 1 buffer px -> logical width 201).
    const uint32_t leftRegion = createRegion({{0, 0, 400, 600}});
    setVisibleRegion(hlId, leftRegion);
    commit(surfId);
    EXPECT_TRUE(pixman_region32_equal(takeDamage().pixman(), CRegion{50, 100, 201, 300}.pixman()));
}

TEST_F(CHyprlandSurfaceTest, MovedVisibleMaskIncludesRenderedOnePixelExpansion) {
    const uint32_t surfId = createSurface({50, 100, 200, 100}, 1);
    const uint32_t hlId   = getHyprlandSurface(surfId);
    takeDamage();

    // Start with mask [10, 20) x [10, 20) at scale 1.
    const uint32_t mask1 = createRegion({{10, 10, 10, 10}});
    setVisibleRegion(hlId, mask1);
    commit(surfId);
    takeDamage();

    // Moving to [30, 40) x [10, 20) changes rendered coverage at [9, 21) and [29, 41)
    // due to CSurfacePassElement::visibleRegion()'s expand(1).
    const uint32_t mask2 = createRegion({{30, 10, 10, 10}});
    setVisibleRegion(hlId, mask2);
    commit(surfId);
    CRegion expected{59, 109, 12, 12};
    expected.add(CBox{79, 109, 12, 12});
    EXPECT_TRUE(pixman_region32_equal(takeDamage().pixman(), expected.pixman()));

    // At fractional monitor scale 1.5x, moving to [50, 60) x [10, 20) must retain
    // outward pixel bounds: [floor(79*1.5), ceil(91*1.5)) = [118, 137) and
    // [floor(99*1.5), ceil(111*1.5)) = [148, 167), y in [163, 182).
    m_monitor->m_scale   = 1.5F;
    const uint32_t mask3 = createRegion({{50, 10, 10, 10}});
    setVisibleRegion(hlId, mask3);
    commit(surfId);
    CRegion expectedFractional{118, 163, 19, 19};
    expectedFractional.add(CBox{148, 163, 19, 19});
    EXPECT_TRUE(pixman_region32_equal(takeDamage().pixman(), expectedFractional.pixman()));
}

TEST_F(CHyprlandSurfaceTest, CroppedAndScaledVisibleRegionMasks) {
    // 1. Oversized and partially out-of-bounds masks clipped to surface bounds.
    const uint32_t surfId = createSurface({50, 100, 400, 300}, 2);
    const uint32_t hlId   = getHyprlandSurface(surfId);
    takeDamage();

    // Oversized mask covering the entire 800x600 buffer: diff lies entirely
    // outside the surface clip box, so damage must be empty.
    const uint32_t oversized = createRegion({{-100, -100, 1000, 800}});
    setVisibleRegion(hlId, oversized);
    commit(surfId);
    EXPECT_TRUE(takeDamage().empty());

    // Partially out-of-bounds mask covering x in [-40, 400): only the hidden
    // right half {400, 0, 400, 600} inside the surface should be damaged.
    const uint32_t partialEdge = createRegion({{-40, 0, 440, 600}});
    setVisibleRegion(hlId, partialEdge);
    commit(surfId);
    EXPECT_TRUE(pixman_region32_equal(takeDamage().pixman(), CRegion{250, 100, 200, 300}.pixman()));

    // 2. Non-uniform scaling via wp_viewport.set_destination (800x600 buffer ->
    //    200x300 surface: sx = 0.25, sy = 0.5).
    const uint32_t viewportId = getViewport(surfId);
    setViewportDestination(viewportId, 200, 300);
    m_view->m_box = {50, 100, 200, 300};
    request(surfId, 1, {wl_resource_get_id(m_buffers.back()->m_resource->getResource()), 0, 0}); // wl_surface.attach
    setVisibleRegion(hlId, 0);
    commit(surfId);
    ASSERT_EQ(m_hlSurface->resource()->m_current.size, Vector2D(200, 300));
    takeDamage();

    // Restrict to top-left buffer quadrant {0, 0, 400, 300} -> logical {0, 0, 100, 150}.
    // Hidden area is the complement inside {50, 100, 200, 300}.
    const uint32_t topLeftQuad = createRegion({{0, 0, 400, 300}});
    setVisibleRegion(hlId, topLeftQuad);
    commit(surfId);
    CRegion expectedViewportHidden{150, 100, 100, 150};
    expectedViewportHidden.add(CBox{50, 250, 200, 150});
    EXPECT_TRUE(pixman_region32_equal(takeDamage().pixman(), expectedViewportHidden.pixman()));

    // Switch to disjoint bottom-right quadrant {400, 300, 400, 300} with monitor
    // scale = 2.0: old expanded logical rect {50, 100, 100.25, 150.5} and new
    // expanded logical rect {149.75, 249.5, 100.25, 150.5} project directly into
    // monitor pixel space without double-rounding.
    m_monitor->m_scale             = 2.F;
    const uint32_t bottomRightQuad = createRegion({{400, 300, 400, 300}});
    setVisibleRegion(hlId, bottomRightQuad);
    commit(surfId);
    CRegion expectedMonitorScaled{100, 200, 201, 301};
    expectedMonitorScaled.add(CBox{299, 499, 201, 301});
    EXPECT_TRUE(pixman_region32_equal(takeDamage().pixman(), expectedMonitorScaled.pixman()));
}

TEST_F(CHyprlandSurfaceTest, ViewportSourceCropMapsVisibleMaskDamageToCroppedCoordinates) {
    // 200x100 buffer cropped via wp_viewport.set_source to its rightmost 100px: [100, 200) x [0, 100).
    const uint32_t surfId     = createSurface({50, 100, 200, 100}, 1);
    const uint32_t viewportId = getViewport(surfId);
    const uint32_t hlId       = getHyprlandSurface(surfId);

    setViewportSource(viewportId, 100.0, 0.0, 100.0, 100.0);
    m_view->m_box = {50, 100, 100, 100};
    request(surfId, 1, {wl_resource_get_id(m_buffers.back()->m_resource->getResource()), 0, 0}); // wl_surface.attach
    commit(surfId);
    ASSERT_EQ(m_hlSurface->resource()->m_current.size, Vector2D(100, 100));
    takeDamage();

    // Set initial mask at buffer x=110..120, y=10..30 -> surface x=10..20 (expanded: 9..21, y=9..31).
    const uint32_t mask1 = createRegion({{110, 10, 10, 20}});
    setVisibleRegion(hlId, mask1);
    commit(surfId);
    takeDamage();

    // Move mask to buffer x=150..160, y=10..30 -> surface x=50..60 (expanded: 49..61, y=9..31).
    // Must damage surface x=9..21 and x=49..61 (global x=59..71 and x=99..111), NOT uncropped x=55..60.
    const uint32_t mask2 = createRegion({{150, 10, 10, 20}});
    setVisibleRegion(hlId, mask2);
    commit(surfId);
    CRegion expectedCropped{59, 109, 12, 22};
    expectedCropped.add(CBox{99, 109, 12, 22});
    EXPECT_TRUE(pixman_region32_equal(takeDamage().pixman(), expectedCropped.pixman()));

    // Changes strictly outside the cropped source region [100, 200) must not damage anything.
    const uint32_t outsideCrop1 = createRegion({{10, 10, 20, 20}});
    setVisibleRegion(hlId, outsideCrop1);
    commit(surfId);
    EXPECT_TRUE(pixman_region32_equal(takeDamage().pixman(), CRegion{99, 109, 12, 22}.pixman()));

    const uint32_t outsideCrop2 = createRegion({{20, 10, 20, 20}});
    setVisibleRegion(hlId, outsideCrop2);
    commit(surfId);
    EXPECT_TRUE(takeDamage().empty());

    // Combine wp_viewport.set_source(100, 0, 100, 100) with set_destination(200, 50)
    // (scale x=2.0, y=0.5 relative to the cropped source).
    setViewportDestination(viewportId, 200, 50);
    m_view->m_box = {50, 100, 200, 50};
    request(surfId, 1, {wl_resource_get_id(m_buffers.back()->m_resource->getResource()), 0, 0}); // wl_surface.attach
    commit(surfId);
    ASSERT_EQ(m_hlSurface->resource()->m_current.size, Vector2D(200, 50));
    takeDamage();

    // Reveal buffer x=110..120, y=10..30 -> expanded buffer [109,121) x [9,31) ->
    // source-relative [9,21) x [9,31) -> scaled [18,42) x [4.5,15.5) -> outward [18,42) x [4,16).
    const uint32_t scaledCropMask = createRegion({{110, 10, 10, 20}});
    setVisibleRegion(hlId, scaledCropMask);
    commit(surfId);
    EXPECT_TRUE(pixman_region32_equal(takeDamage().pixman(), CRegion{68, 104, 24, 12}.pixman()));

    // Panning wp_viewport.set_source while an active visible mask is present
    // (without changing the mask or sending wl_surface.damage) moves the rendered
    // mask on screen and must damage the full surface box.
    setViewportSource(viewportId, 50.0, 0.0, 100.0, 100.0);
    commit(surfId);
    EXPECT_TRUE(pixman_region32_equal(takeDamage().pixman(), CRegion{50, 100, 200, 50}.pixman()));
}

TEST_F(CHyprlandSurfaceTest, SetOpacityDamagesFullSurfaceOnlyWhenChanged) {
    const uint32_t surfId = createSurface({50, 100, 400, 300});
    const uint32_t hlId   = getHyprlandSurface(surfId);
    takeDamage();

    setOpacity(hlId, 0.5);
    commit(surfId);
    EXPECT_TRUE(pixman_region32_equal(takeDamage().pixman(), CRegion{50, 100, 400, 300}.pixman()));

    // Unchanged opacity on a real commit (with pending protocol or surface update)
    // must not damage anything.
    setOpacity(hlId, 0.5);
    commit(surfId);
    EXPECT_TRUE(takeDamage().empty());

    damageSurface(surfId, 10, 20, 30, 15);
    commit(surfId);
    EXPECT_TRUE(takeDamage().empty());

    // Changing opacity and visible region together must damage the full surface.
    const uint32_t leftRegion = createRegion({{0, 0, 200, 300}});
    setOpacity(hlId, 0.75);
    setVisibleRegion(hlId, leftRegion);
    commit(surfId);
    EXPECT_TRUE(pixman_region32_equal(takeDamage().pixman(), CRegion{50, 100, 400, 300}.pixman()));
}

TEST_F(CHyprlandSurfaceTest, DestroyDamagesOnlyChangedVisibleRegionOnCommit) {
    const uint32_t surfId = createSurface({50, 100, 400, 300}, 2);
    const uint32_t hlId   = getHyprlandSurface(surfId);
    takeDamage();

    const uint32_t leftRegion = createRegion({{0, 0, 400, 600}});
    setVisibleRegion(hlId, leftRegion);
    commit(surfId);
    EXPECT_TRUE(pixman_region32_equal(takeDamage().pixman(), CRegion{250, 100, 200, 300}.pixman()));

    destroyHyprlandSurface(hlId);
    EXPECT_FALSE(m_hlSurface->m_visibleRegion.empty());
    EXPECT_TRUE(takeDamage().empty());

    // Destroying resets visible region to empty (whole surface visible), damaging
    // only the previously hidden right half: {250, 100, 200, 300}.
    commit(surfId);
    EXPECT_TRUE(m_hlSurface->m_visibleRegion.empty());
    EXPECT_TRUE(pixman_region32_equal(takeDamage().pixman(), CRegion{250, 100, 200, 300}.pixman()));

    // Re-creating and destroying with default state (opacity 1.0, empty region)
    // must not damage anything on commit.
    const uint32_t hlId2 = getHyprlandSurface(surfId);
    destroyHyprlandSurface(hlId2);
    commit(surfId);
    EXPECT_TRUE(takeDamage().empty());
}

TEST_F(CHyprlandSurfaceTest, WaylandWindowRatioCroppedUVMapsVisibleMaskDamageAccurately) {
    // Settled Wayland window at scale 1 with 200x100 surface/buffer and 100x100
    // assigned and reported window size: !surface->small(), while calculateSurfaceUV()
    // crops uvBR.x to 0.5 via its RATIO adjustment.
    const uint32_t surfId = createWindowSurface({50, 100, 100, 100}, {200, 100}, {100, 100}, 1);
    ASSERT_FALSE(m_hlSurface->small());
    const uint32_t hlId = getHyprlandSurface(surfId);
    takeDamage();

    // Set initial mask [20, 30) x [10, 20) -> expanded [19, 31) x [9, 21).
    // With uvBR.x = 0.5, scale is (1/0.5)*(100/200) = 1.0, so surface x=19..31
    // (global x=69..81) is visible, and the complement inside {50, 100, 100, 100} is hidden.
    const uint32_t mask1 = createRegion({{20, 10, 10, 10}});
    setVisibleRegion(hlId, mask1);
    commit(surfId);
    CRegion expectedHidden{50, 100, 100, 100};
    expectedHidden.subtract(CBox{69, 109, 12, 12});
    EXPECT_TRUE(pixman_region32_equal(takeDamage().pixman(), expectedHidden.pixman()));

    // Move mask to [40, 50) x [10, 20) -> must damage x=19..31 and x=39..51 in surface
    // coordinates (global x=69..81 and x=89..101), NOT uncropped x=9..16.
    const uint32_t mask2 = createRegion({{40, 10, 10, 10}});
    setVisibleRegion(hlId, mask2);
    commit(surfId);
    CRegion expectedMove{69, 109, 12, 12};
    expectedMove.add(CBox{89, 109, 12, 12});
    EXPECT_TRUE(pixman_region32_equal(takeDamage().pixman(), expectedMove.pixman()));

    // Masks strictly inside the cropped-out right half x=[120, 140) lie outside the
    // visible 100x100 window box after UV scaling.
    const uint32_t croppedOut1 = createRegion({{120, 10, 20, 20}});
    setVisibleRegion(hlId, croppedOut1);
    commit(surfId);
    EXPECT_TRUE(pixman_region32_equal(takeDamage().pixman(), CRegion{89, 109, 12, 12}.pixman()));

    const uint32_t croppedOut2 = createRegion({{150, 10, 20, 20}});
    setVisibleRegion(hlId, croppedOut2);
    commit(surfId);
    EXPECT_TRUE(takeDamage().empty());
}

TEST_F(CHyprlandSurfaceTest, ExpandedUndersizedUVDamagesExpandedEdgesOnMaskTransitions) {
    *CConfigValue<Config::BOOL>("render:expand_undersized_textures").ptr() = true;

    // 100x100 surface/buffer with 200x100 assigned window size and 100x100 reported
    // size: !surface->small(), while calculateSurfaceUV() expands uvBR.x to 2.0 via RATIO.
    const uint32_t surfId = createWindowSurface({50, 100, 200, 100}, {100, 100}, {100, 100}, 1);
    ASSERT_FALSE(m_hlSurface->small());
    const uint32_t hlId = getHyprlandSurface(surfId);
    takeDamage();

    // Transition from unrestricted (covers expanded x=0..200) to full buffer {0, 0, 100, 100}
    // (expanded to {-1, -1, 102, 102}, covering x=0..101): must damage the newly hidden
    // expanded edge x=101..200 (global x=151..250).
    const uint32_t fullBufMask = createRegion({{0, 0, 100, 100}});
    setVisibleRegion(hlId, fullBufMask);
    commit(surfId);
    EXPECT_TRUE(pixman_region32_equal(takeDamage().pixman(), CRegion{151, 100, 99, 100}.pixman()));

    // Clearing back to unrestricted must damage the reappearing expanded edge x=101..200.
    setVisibleRegion(hlId, 0);
    commit(surfId);
    EXPECT_TRUE(pixman_region32_equal(takeDamage().pixman(), CRegion{151, 100, 99, 100}.pixman()));
}

TEST_F(CHyprlandSurfaceTest, MultiMonitorVisibleMaskDamageUsesPerMonitorUV) {
    // Second monitor at scale 1.5 where SCALE_UNAWARE skips RATIO cropping for a scale-1
    // surface without wp_viewport.destination, while m_monitor (scale 1.0) applies RATIO=0.5.
    auto monitor2               = makeShared<Monitor::CMonitor>(makeShared<CHyprlandSurfaceTestOutput>());
    monitor2->m_self            = monitor2;
    monitor2->m_position        = {0, 0};
    monitor2->m_size            = {1920, 1080};
    monitor2->m_pixelSize       = {2880, 1620};
    monitor2->m_transformedSize = {2880, 1620};
    monitor2->m_scale           = 1.5F;
    monitor2->m_damage.setSize(monitor2->m_transformedSize);
    monitor2->m_damage.rotate();
    Event::bus()->m_events.monitor.added.emit(monitor2);

    const uint32_t surfId = createWindowSurface({0, 0, 100, 100}, {200, 100}, {100, 100}, 1);
    const uint32_t hlId   = getHyprlandSurface(surfId);
    takeDamage();
    monitor2->m_damage.rotate();

    const uint32_t mask1 = createRegion({{20, 10, 10, 10}});
    setVisibleRegion(hlId, mask1);
    commit(surfId);
    takeDamage();
    monitor2->m_damage.rotate();

    const uint32_t mask2 = createRegion({{40, 10, 10, 10}});
    setVisibleRegion(hlId, mask2);
    commit(surfId);

    // Monitor 1 (scale 1.0): RATIO crops uvBR.x = 0.5 -> logical scale (1, 1) -> [19,31) & [39,51).
    CRegion expectedMon1{19, 9, 12, 12};
    expectedMon1.add(CBox{39, 9, 12, 12});
    EXPECT_TRUE(pixman_region32_equal(takeDamage().pixman(), expectedMon1.pixman()));

    // Monitor 2 (scale 1.5): SCALE_UNAWARE skips RATIO -> uvBR.x = 1.0 -> logical scale (0.5, 1.0)
    // -> logical x=[9.5, 15.5) and [19.5, 25.5), y=[9, 21) -> 1.5x pixels x=[14, 24) and [29, 39), y=[13, 32).
    CRegion expectedMon2{14, 13, 10, 19};
    expectedMon2.add(CBox{29, 13, 10, 19});
    CRegion mon2Damage = monitor2->m_damage.getBufferDamage(1);
    EXPECT_TRUE(pixman_region32_equal(mon2Damage.pixman(), expectedMon2.pixman()));
}

TEST_F(CHyprlandSurfaceTest, MisalignedFSV1UVMapsVisibleMaskDamageAccurately) {
    // Fractional monitor scale 1.5x with scale=1 surface and 151x151 buffer on a
    // 100x100 logical box (projBox = 150x150, off by 1px): isMisalignedFSV1 adjusts
    // uvBR to 150/151 so buffer pixels map 1:1 to monitor pixels without scaling drift.
    m_monitor->m_scale    = 1.5F;
    const uint32_t surfId = createWindowSurface({0, 0, 100, 100}, {151, 151}, {100, 100}, 1);
    const uint32_t hlId   = getHyprlandSurface(surfId);
    takeDamage();

    const uint32_t mask1 = createRegion({{121, 22, 19, 19}});
    setVisibleRegion(hlId, mask1);
    commit(surfId);
    takeDamage();

    // Move mask to [61, 80) x [22, 41): expanded buffer rects [120, 141) x [21, 42)
    // and [60, 81) x [21, 42) map 1:1 in 1.5x monitor pixels -> {120, 21, 21, 21}
    // and {60, 21, 21, 21} (whereas without misalignedFSV1, 141 * 150/151 = 140.006 -> 141,
    // 120 * 150/151 = 119.2 -> floor 119!).
    const uint32_t mask2 = createRegion({{61, 22, 19, 19}});
    setVisibleRegion(hlId, mask2);
    commit(surfId);
    CRegion expected{120, 21, 21, 21};
    expected.add(CBox{60, 21, 21, 21});
    EXPECT_TRUE(pixman_region32_equal(takeDamage().pixman(), expected.pixman()));
}

TEST_F(CHyprlandSurfaceTest, BufferSizeChangeWithActiveMaskDamagesFullSurface) {
    const uint32_t surfId = createWindowSurface({50, 100, 100, 100}, {100, 100}, {100, 100}, 1);
    const uint32_t hlId   = getHyprlandSurface(surfId);
    takeDamage();

    const uint32_t mask = createRegion({{20, 20, 40, 40}});
    setVisibleRegion(hlId, mask);
    commit(surfId);
    takeDamage();

    // Attaching a new buffer of the SAME size with an active mask must NOT trigger
    // full-surface mappingChanged damage.
    auto sameSizeBuf                  = makeShared<CHyprlandSurfaceTestBuffer>();
    auto sameSizeWire                 = makeShared<CWlBuffer>(m_client, 1, m_nextID++);
    sameSizeBuf->m_resource           = CWLBufferResource::create(sameSizeWire);
    sameSizeBuf->m_resource->m_buffer = sameSizeBuf;
    sameSizeBuf->size                 = {100, 100};
    sameSizeBuf->m_texture            = makeShared<CHyprlandSurfaceTestTexture>();
    m_buffers.emplace_back(sameSizeBuf);

    request(surfId, 1, {wl_resource_get_id(sameSizeBuf->m_resource->getResource()), 0, 0}); // wl_surface.attach
    damageSurface(surfId, 0, 0, 1, 1);
    commit(surfId);
    EXPECT_TRUE(takeDamage().empty());

    // Attaching a buffer of a DIFFERENT size (200x100) without updating viewport,
    // scale, or transform changes UV/buffer mapping and must damage the full surface.
    auto resizedBuf                  = makeShared<CHyprlandSurfaceTestBuffer>();
    auto resizedWire                 = makeShared<CWlBuffer>(m_client, 1, m_nextID++);
    resizedBuf->m_resource           = CWLBufferResource::create(resizedWire);
    resizedBuf->m_resource->m_buffer = resizedBuf;
    resizedBuf->size                 = {200, 100};
    resizedBuf->m_texture            = makeShared<CHyprlandSurfaceTestTexture>();
    m_buffers.emplace_back(resizedBuf);

    request(surfId, 1, {wl_resource_get_id(resizedBuf->m_resource->getResource()), 0, 0}); // wl_surface.attach
    damageSurface(surfId, 0, 0, 1, 1);
    commit(surfId);
    EXPECT_TRUE(pixman_region32_equal(takeDamage().pixman(), CRegion{50, 100, 100, 100}.pixman()));
}

TEST_F(CHyprlandSurfaceTest, ScaledSubsurfaceDamagesProjectedBox) {
    // Parent window at {50, 100} animating from 100x100 reportedSize to 200x200
    // current size -> subsurface renderScale() is {2.0, 2.0}.
    const uint32_t parentSurfId = createWindowSurface({50, 100, 100, 100}, {100, 100}, {100, 100}, 1);
    auto           workspace    = makeShared<CHlSurfTestWorkspace>(m_monitor);
    workspace->m_self           = workspace;
    workspace->m_forceRendering = true;
    m_window->m_workspace       = workspace;
    auto subHead                = Desktop::View::CSubsurface::create(m_window);
    subHead->m_self             = subHead;

    m_window->sizeAnimation()->setValueAndWarp({200, 200});
    *m_window->sizeAnimation() = Vector2D{250, 250};
    ASSERT_TRUE(m_window->sizeAnimation()->isBeingAnimated());
    ASSERT_EQ(m_window->size(Desktop::View::IGeometric::GEOMETRIC_CURRENT), Vector2D(200, 200));

    const uint32_t subcompId = m_nextID++;
    PROTO::subcompositor->bindManager(m_client, nullptr, 1, subcompId);

    const uint32_t         childSurfId = m_nextID++;
    SP<CWLSurfaceResource> childSurf;
    auto                   newSurfListener = PROTO::compositor->m_events.newSurface.listen([&](SP<CWLSurfaceResource> s) { childSurf = s; });
    request(m_compositorId, 0, {childSurfId}); // wl_compositor.create_surface
    ASSERT_TRUE(childSurf);

    const uint32_t wlSubId = m_nextID++;
    request(subcompId, 1, {wlSubId, childSurfId, parentSurfId}); // wl_subcompositor.get_subsurface
    request(wlSubId, 1, {10, 15});                               // wl_subsurface.set_position(10, 15)
    request(wlSubId, 5);                                         // wl_subsurface.set_desync

    auto childBuf                  = makeShared<CHyprlandSurfaceTestBuffer>();
    auto childWire                 = makeShared<CWlBuffer>(m_client, 1, m_nextID++);
    childBuf->m_resource           = CWLBufferResource::create(childWire);
    childBuf->m_resource->m_buffer = childBuf;
    childBuf->size                 = {20, 30};
    childBuf->m_texture            = makeShared<CHyprlandSurfaceTestTexture>();
    m_buffers.emplace_back(childBuf);

    request(childSurfId, 1, {wl_resource_get_id(childBuf->m_resource->getResource()), 0, 0}); // wl_surface.attach
    commit(childSurfId);
    commit(parentSurfId);
    childSurf->m_mapped = true;
    takeDamage();

    // Unprojected subsurface box is {50+10, 100+15, 20, 30} = {60, 115, 20, 30}.
    // With renderScale() = {2, 2}, projected box is {50 + 10*2, 100 + 15*2, 20*2, 30*2} = {70, 130, 40, 60}.
    const uint32_t childHlId = getHyprlandSurface(childSurfId);
    const uint32_t mask      = createRegion({{0, 0, 10, 10}});
    setVisibleRegion(childHlId, mask);
    commit(childSurfId);
    EXPECT_TRUE(pixman_region32_equal(takeDamage().pixman(), CRegion{70, 130, 40, 60}.pixman()));

    setOpacity(childHlId, 0.5);
    commit(childSurfId);
    EXPECT_TRUE(pixman_region32_equal(takeDamage().pixman(), CRegion{70, 130, 40, 60}.pixman()));

    childSurf->m_mapped = false;
    subHead.reset();
}

TEST_F(CHyprlandSurfaceTest, RoundedTextureSizeProjectsVisibleMaskDamageAccurately) {
    // At 1.25x monitor scale, a 102x102 logical surface with a 204x204 buffer (scale 2)
    // rounds its rendered texture size up to 128x128. CSurfacePassElement::visibleRegion()
    // scales mask [2, 7) (expanded to [1, 8)) by 128/204 -> [0, ceil(5.0196)) = [0, 6).
    m_monitor->m_scale    = 1.25F;
    const uint32_t surfId = createSurface({0, 0, 102, 102}, 2);
    const uint32_t hlId   = getHyprlandSurface(surfId);
    takeDamage();

    const uint32_t mask1 = createRegion({{2, 2, 5, 5}});
    setVisibleRegion(hlId, mask1);
    commit(surfId);
    takeDamage();

    // Moving to a disjoint mask [102, 107) (expanded to [101, 108) -> [63, 68)) must
    // damage column/row 5 of the old mask ([0, 6)), not just [0, 5).
    const uint32_t mask2 = createRegion({{102, 102, 5, 5}});
    setVisibleRegion(hlId, mask2);
    commit(surfId);

    CRegion expected{0, 0, 6, 6};
    expected.add(CBox{63, 63, 5, 5});
    EXPECT_TRUE(pixman_region32_equal(takeDamage().pixman(), expected.pixman()));
}

TEST_F(CHyprlandSurfaceTest, DestroyWithSameCommitBufferResizeDamagesFullSurface) {
    const uint32_t surfId = createSurface({50, 100, 200, 100}, 1);
    const uint32_t vpId   = getViewport(surfId);
    setViewportDestination(vpId, 200, 100);
    commit(surfId);
    takeDamage();

    const uint32_t hlId = getHyprlandSurface(surfId);
    const uint32_t mask = createRegion({{0, 0, 100, 100}});
    setVisibleRegion(hlId, mask);
    commit(surfId);
    takeDamage();

    // Destroying hyprland_surface_v1 and shrinking the buffer to 100x100 in the
    // same commit (with fixed viewport destination 200x100) reveals the right half;
    // m_lastMapping must stay intact across destroy() so mappingChanged fires.
    destroyHyprlandSurface(hlId);

    auto smallBuf                  = makeShared<CHyprlandSurfaceTestBuffer>();
    auto smallWire                 = makeShared<CWlBuffer>(m_client, 1, m_nextID++);
    smallBuf->m_resource           = CWLBufferResource::create(smallWire);
    smallBuf->m_resource->m_buffer = smallBuf;
    smallBuf->size                 = {100, 100};
    smallBuf->m_texture            = makeShared<CHyprlandSurfaceTestTexture>();
    m_buffers.emplace_back(smallBuf);

    request(surfId, 1, {wl_resource_get_id(smallBuf->m_resource->getResource()), 0, 0}); // wl_surface.attach
    commit(surfId);
    EXPECT_TRUE(pixman_region32_equal(takeDamage().pixman(), CRegion{50, 100, 200, 100}.pixman()));
}

TEST_F(CHyprlandSurfaceTest, SyncedSubsurfaceMappingChangeDamagesOnceAcrossParentCommits) {
    const uint32_t parentSurfId = createWindowSurface({50, 100, 400, 300}, {400, 300}, {400, 300}, 1);
    auto           workspace    = makeShared<CHlSurfTestWorkspace>(m_monitor);
    workspace->m_self           = workspace;
    workspace->m_forceRendering = true;
    m_window->m_workspace       = workspace;
    auto subHead                = Desktop::View::CSubsurface::create(m_window);
    subHead->m_self             = subHead;

    const uint32_t subcompId = m_nextID++;
    PROTO::subcompositor->bindManager(m_client, nullptr, 1, subcompId);

    const uint32_t         childSurfId = m_nextID++;
    SP<CWLSurfaceResource> childSurf;
    auto                   newSurfListener = PROTO::compositor->m_events.newSurface.listen([&](SP<CWLSurfaceResource> s) { childSurf = s; });
    request(m_compositorId, 0, {childSurfId});
    ASSERT_TRUE(childSurf);

    const uint32_t wlSubId = m_nextID++;
    request(subcompId, 1, {wlSubId, childSurfId, parentSurfId});
    request(wlSubId, 1, {10, 20}); // wl_subsurface.set_position(10, 20), synchronized by default

    auto childBuf                  = makeShared<CHyprlandSurfaceTestBuffer>();
    auto childWire                 = makeShared<CWlBuffer>(m_client, 1, m_nextID++);
    childBuf->m_resource           = CWLBufferResource::create(childWire);
    childBuf->m_resource->m_buffer = childBuf;
    childBuf->size                 = {100, 80};
    childBuf->m_texture            = makeShared<CHyprlandSurfaceTestTexture>();
    m_buffers.emplace_back(childBuf);

    request(childSurfId, 1, {wl_resource_get_id(childBuf->m_resource->getResource()), 0, 0});
    commit(childSurfId);
    commit(parentSurfId);
    childSurf->m_mapped = true;
    takeDamage();

    const uint32_t childHlId = getHyprlandSurface(childSurfId);
    const uint32_t mask      = createRegion({{10, 10, 40, 30}});
    setVisibleRegion(childHlId, mask);
    commit(childSurfId);
    commit(parentSurfId);
    takeDamage();

    // Commit a viewport change on the synced subsurface, then a second unrelated
    // subsurface commit before parent commits. The parent commit must detect the
    // mapping change once, and a follow-up parent commit must emit no damage.
    const uint32_t vpId = getViewport(childSurfId);
    setViewportDestination(vpId, 100, 80);
    commit(childSurfId);
    commit(childSurfId);
    commit(parentSurfId);
    EXPECT_TRUE(pixman_region32_equal(takeDamage().pixman(), CRegion{60, 120, 100, 80}.pixman()));

    commit(parentSurfId);
    EXPECT_TRUE(takeDamage().empty());

    childSurf->m_mapped = false;
    subHead.reset();
}

TEST_F(CHyprlandSurfaceTest, DestroyWithoutHlSurfaceCleansUpWrapperOnCommit) {
    const uint32_t         surfId = m_nextID++;
    SP<CWLSurfaceResource> rawSurf;
    auto                   newSurfListener = PROTO::compositor->m_events.newSurface.listen([&](SP<CWLSurfaceResource> s) { rawSurf = s; });
    request(m_compositorId, 0, {surfId});
    ASSERT_TRUE(rawSurf);
    ASSERT_FALSE(Desktop::View::CWLSurface::fromResource(rawSurf));

    const uint32_t hlId = getHyprlandSurface(surfId);
    destroyHyprlandSurface(hlId);
    commit(surfId);

    // Wrapper must have been cleaned up so re-creating hyprland_surface_v1 succeeds cleanly.
    const uint32_t hlId2 = getHyprlandSurface(surfId);
    destroyHyprlandSurface(hlId2);
    commit(surfId);
    EXPECT_TRUE(takeDamage().empty());
}
