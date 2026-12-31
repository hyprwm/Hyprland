#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fcntl.h>
#include <format>
#include <print>
#include <string>
#include <sys/mman.h>
#include <unistd.h>

#include <wayland-client.h>
#include <wayland.hpp>
#include <xdg-shell.hpp>

#include <hyprutils/memory/Casts.hpp>
#include <hyprutils/memory/SharedPtr.hpp>

using namespace Hyprutils::Memory;

// A plain toplevel with a pointer, which deliberately never binds zwp_primary_selection_device_manager_v1.

struct SState {
    wl_display*                    display = nullptr;
    CSharedPointer<CCWlRegistry>   registry;
    CSharedPointer<CCWlCompositor> compositor;
    CSharedPointer<CCWlShm>        shm;
    CSharedPointer<CCWlSeat>       seat;
    CSharedPointer<CCWlPointer>    pointer;
    CSharedPointer<CCXdgWmBase>    xdgWm;

    CSharedPointer<CCWlShmPool>    shmPool;
    CSharedPointer<CCWlBuffer>     shmBuffer;
    int                            shmFD = -1;

    CSharedPointer<CCWlSurface>    surface;
    CSharedPointer<CCXdgSurface>   xdgSurface;
    CSharedPointer<CCXdgToplevel>  toplevel;

    bool                           shouldExit = false;
};

constexpr int WIDTH  = 640;
constexpr int HEIGHT = 480;

static void   clientLog(const std::string& message) {
    std::println("{}", message);
    std::fflush(stdout);
}

static bool bindGlobals(SState& state) {
    state.registry = makeShared<CCWlRegistry>(rc<wl_proxy*>(wl_display_get_registry(state.display)));

    state.registry->setGlobal([&state](CCWlRegistry* registry, uint32_t id, const char* interface, uint32_t version) {
        const std::string INTERFACE = interface;
        const auto        REGISTRY  = rc<wl_registry*>(registry->resource());

        if (INTERFACE == "wl_compositor")
            state.compositor = makeShared<CCWlCompositor>(rc<wl_proxy*>(wl_registry_bind(REGISTRY, id, &wl_compositor_interface, std::min(version, 6U))));
        else if (INTERFACE == "wl_shm")
            state.shm = makeShared<CCWlShm>(rc<wl_proxy*>(wl_registry_bind(REGISTRY, id, &wl_shm_interface, 1)));
        else if (INTERFACE == "wl_seat")
            state.seat = makeShared<CCWlSeat>(rc<wl_proxy*>(wl_registry_bind(REGISTRY, id, &wl_seat_interface, 1)));
        else if (INTERFACE == "xdg_wm_base")
            state.xdgWm = makeShared<CCXdgWmBase>(rc<wl_proxy*>(wl_registry_bind(REGISTRY, id, &xdg_wm_base_interface, 1)));
    });
    state.registry->setGlobalRemove([](CCWlRegistry*, uint32_t) {});

    wl_display_roundtrip(state.display);
    return state.compositor && state.shm && state.seat && state.xdgWm;
}

static bool createBuffer(SState& state) {
    constexpr size_t STRIDE = WIDTH * 4;
    constexpr size_t SIZE   = HEIGHT * STRIDE;

    const auto       NAME = std::format("/wl-shm-primary-selection-{}", getpid());
    state.shmFD           = shm_open(NAME.c_str(), O_RDWR | O_CREAT | O_EXCL, 0600);
    if (state.shmFD < 0)
        return false;

    if (shm_unlink(NAME.c_str()) < 0 || ftruncate(state.shmFD, SIZE) < 0)
        return false;

    state.shmPool   = makeShared<CCWlShmPool>(state.shm->sendCreatePool(state.shmFD, SIZE));
    state.shmBuffer = makeShared<CCWlBuffer>(state.shmPool->sendCreateBuffer(0, WIDTH, HEIGHT, STRIDE, WL_SHM_FORMAT_XRGB8888));
    return state.shmBuffer && state.shmBuffer->resource();
}

static bool setupSurface(SState& state) {
    state.xdgWm->setPing([&state](CCXdgWmBase*, uint32_t serial) { state.xdgWm->sendPong(serial); });

    state.pointer    = makeShared<CCWlPointer>(state.seat->sendGetPointer());
    state.surface    = makeShared<CCWlSurface>(state.compositor->sendCreateSurface());
    state.xdgSurface = makeShared<CCXdgSurface>(state.xdgWm->sendGetXdgSurface(state.surface->resource()));
    state.toplevel   = makeShared<CCXdgToplevel>(state.xdgSurface->sendGetToplevel());
    if (!state.pointer->resource() || !state.surface->resource() || !state.xdgSurface->resource() || !state.toplevel->resource())
        return false;

    state.toplevel->setClose([&state](CCXdgToplevel*) { state.shouldExit = true; });
    state.xdgSurface->setConfigure([&state](CCXdgSurface*, uint32_t serial) {
        state.xdgSurface->sendAckConfigure(serial);
        state.surface->sendAttach(state.shmBuffer.get(), 0, 0);
        state.surface->sendDamageBuffer(0, 0, WIDTH, HEIGHT);
        state.surface->sendCommit();
    });

    state.toplevel->sendSetTitle("Primary selection test client");
    state.toplevel->sendSetAppId("primary-selection");

    state.surface->sendAttach(nullptr, 0, 0);
    state.surface->sendCommit();
    return true;
}

static void disconnect(SState& state) {
    const auto DISPLAY = state.display;
    if (!DISPLAY)
        return;

    state.toplevel.reset();
    state.xdgSurface.reset();
    state.surface.reset();
    state.shmBuffer.reset();
    state.shmPool.reset();
    state.pointer.reset();
    state.xdgWm.reset();
    state.seat.reset();
    state.shm.reset();
    state.compositor.reset();
    state.registry.reset();

    if (state.shmFD >= 0)
        close(state.shmFD);

    state.display = nullptr;
    wl_display_flush(DISPLAY);
    wl_display_disconnect(DISPLAY);
}

int main() {
    SState state;
    state.display = wl_display_connect(nullptr);
    if (!state.display) {
        clientLog("failed to connect to Wayland display");
        return 1;
    }

    if (!bindGlobals(state) || !createBuffer(state) || !setupSurface(state)) {
        clientLog("failed to set up test surface");
        disconnect(state);
        return 1;
    }

    wl_display_flush(state.display);
    while (!state.shouldExit && wl_display_dispatch(state.display) != -1) {
        ;
    }

    disconnect(state);
    return 0;
}
