#include "PrimarySelection.hpp"
#include "globals.hpp"

#include <src/seat/SeatManager.hpp>
#include <src/protocols/platform/core/Seat.hpp>
#include <hyprutils/utils/ScopeGuard.hpp>

#define private public
#include <src/protocols/platform/selection/PrimarySelection.hpp>
#undef private

extern "C" {
#include <lua.h>
#include <lauxlib.h>
}

namespace PrimarySelection {
    class CDataSourceSpy : public IDataSource {
      public:
        std::vector<std::string> mimes() override {
            // No mimes: offers sent to data-control clients stay inert.
            return {};
        }

        void send(const std::string&, Hyprutils::OS::CFileDescriptor) override {
            ;
        }

        void accepted(const std::string&) override {
            ;
        }

        void cancelled() override {
            ++m_cancelCalls;
        }

        void error(uint32_t, const std::string&) override {
            ;
        }

        int m_cancelCalls = 0;
    };

    static std::string runTest() {
        const auto FOCUS = Seat::mgr()->state().pointerFocusResource.lock();
        if (!FOCUS)
            return "Primary selection test requires pointer focus";

        if (PROTO::primarySelection->dataDeviceForClient(FOCUS->client()))
            return "Primary selection test requires pointer focus on a client without a primary selection device";

        const auto                    OLD    = Seat::mgr()->m_selection.currentPrimarySelection.lock();
        const auto                    FIRST  = makeShared<CDataSourceSpy>();
        const auto                    SECOND = makeShared<CDataSourceSpy>();
        Hyprutils::Utils::CScopeGuard restore([&] { Seat::mgr()->setCurrentPrimarySelection(OLD); });

        Seat::mgr()->setCurrentPrimarySelection(FIRST);
        if (Seat::mgr()->m_selection.currentPrimarySelection.get() != FIRST.get())
            return "Seat dropped the primary selection when the focused client has no primary selection device";

        // A replaced source must be cancelled, or its owner (e.g. wl-copy) lingers forever.
        Seat::mgr()->setCurrentPrimarySelection(SECOND);
        if (FIRST->m_cancelCalls != 1)
            return std::format("Expected the replaced source to be cancelled once, got {}", FIRST->m_cancelCalls);

        return {};
    }

    static int luaExpectPrimarySelectionCancel(lua_State* L) {
        bool failed = false;
        {
            const auto ERROR = runTest();
            failed           = !ERROR.empty();
            if (failed)
                lua_pushstring(L, ERROR.c_str());
        }
        // All C++ state, including the restoration guard, is gone before Lua can longjmp.
        return failed ? lua_error(L) : 0;
    }

    void registerFunctions() {
        if (!HyprlandAPI::addLuaFunction(PHANDLE, "test", "expect_primary_selection_cancel", luaExpectPrimarySelectionCancel))
            LOG(Log::ERR, "hyprtester plugin: failed to register hl.plugin.test.expect_primary_selection_cancel");
    }
}
