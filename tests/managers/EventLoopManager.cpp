#include <managers/eventLoop/EventLoopManager.hpp>

#include <wayland-server-core.h>

#include <gtest/gtest.h>

class CEventLoopManagerTest : public ::testing::Test {
  protected:
    void SetUp() override {
        m_display = wl_display_create();
        ASSERT_NE(m_display, nullptr);

        m_previousEventLoop = std::move(g_pEventLoopManager);
        g_pEventLoopManager = makeUnique<CEventLoopManager>(m_display, wl_display_get_event_loop(m_display));
    }

    void TearDown() override {
        g_pEventLoopManager = std::move(m_previousEventLoop);
        wl_display_destroy(m_display);
    }

    void dispatchIdle() {
        wl_event_loop_dispatch_idle(wl_display_get_event_loop(m_display));
    }

    wl_display*           m_display = nullptr;
    UP<CEventLoopManager> m_previousEventLoop;
};

TEST_F(CEventLoopManagerTest, doLaterLockCancelsWhilePending) {
    bool ran  = false;
    auto lock = g_pEventLoopManager->doLaterLock([&ran] { ran = true; });

    lock.reset();
    dispatchIdle();

    EXPECT_FALSE(ran);
}

TEST_F(CEventLoopManagerTest, doLaterLockCancelsWithinRunningBatch) {
    bool                      ranSecond = false;
    UP<SEventLoopDoLaterLock> secondLock;

    auto                      firstLock = g_pEventLoopManager->doLaterLock([&secondLock] { secondLock.reset(); });
    secondLock                          = g_pEventLoopManager->doLaterLock([&ranSecond] { ranSecond = true; });

    dispatchIdle();

    EXPECT_FALSE(ranSecond);
}

TEST_F(CEventLoopManagerTest, doLaterLockCanBeDroppedByItsOwnCallback) {
    bool                      ran = false;
    UP<SEventLoopDoLaterLock> lock;

    lock = g_pEventLoopManager->doLaterLock([&] {
        lock.reset();
        ran = true;
    });

    dispatchIdle();

    EXPECT_TRUE(ran);
}
