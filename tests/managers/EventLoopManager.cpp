#include <managers/eventLoop/EventLoopManager.hpp>
#include <managers/eventLoop/EventLoopTimer.hpp>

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

static constexpr auto EXPIRED = std::chrono::milliseconds(-1);

TEST_F(CEventLoopManagerTest, timerFiresOnlyWhileOwned) {
    int  ranOwned   = 0;
    int  ranDropped = 0;

    auto owned   = makeShared<CEventLoopTimer>(EXPIRED, [&ranOwned](SP<CEventLoopTimer>, void*) { ++ranOwned; }, nullptr);
    auto dropped = makeShared<CEventLoopTimer>(EXPIRED, [&ranDropped](SP<CEventLoopTimer>, void*) { ++ranDropped; }, nullptr);

    g_pEventLoopManager->addTimer(owned);
    g_pEventLoopManager->addTimer(dropped);

    WP<CEventLoopTimer> weakDropped = dropped;
    dropped.reset();

    // the manager doesn't keep timers alive
    EXPECT_TRUE(weakDropped.expired());

    g_pEventLoopManager->onTimerFire();

    EXPECT_EQ(ranOwned, 1);
    EXPECT_EQ(ranDropped, 0);
}

TEST_F(CEventLoopManagerTest, removedTimerDoesNotFireInSamePass) {
    bool                ranSecond = false;
    SP<CEventLoopTimer> second;

    auto                first = makeShared<CEventLoopTimer>(EXPIRED, [&second](SP<CEventLoopTimer>, void*) { g_pEventLoopManager->removeTimer(second); }, nullptr);
    second                    = makeShared<CEventLoopTimer>(EXPIRED, [&ranSecond](SP<CEventLoopTimer>, void*) { ranSecond = true; }, nullptr);

    g_pEventLoopManager->addTimer(first);
    g_pEventLoopManager->addTimer(second);
    g_pEventLoopManager->onTimerFire();

    EXPECT_FALSE(ranSecond);
}

TEST_F(CEventLoopManagerTest, timerCallbackMayDropItsOwner) {
    bool                armedInCallback = true;
    SP<CEventLoopTimer> timer;

    timer = makeShared<CEventLoopTimer>(
        EXPIRED,
        [&](SP<CEventLoopTimer> self, void*) {
            timer.reset();
            armedInCallback = self->armed();
        },
        nullptr);

    g_pEventLoopManager->addTimer(timer);
    g_pEventLoopManager->onTimerFire();

    EXPECT_FALSE(timer);
    EXPECT_FALSE(armedInCallback);
}

TEST_F(CEventLoopManagerTest, timerAddedDuringFireRunsNextPass) {
    int                 ranAdded = 0;
    SP<CEventLoopTimer> added;

    auto                adder = makeShared<CEventLoopTimer>(
        EXPIRED,
        [&](SP<CEventLoopTimer>, void*) {
            added = makeShared<CEventLoopTimer>(EXPIRED, [&ranAdded](SP<CEventLoopTimer>, void*) { ++ranAdded; }, nullptr);
            g_pEventLoopManager->addTimer(added);
        },
        nullptr);

    g_pEventLoopManager->addTimer(adder);

    g_pEventLoopManager->onTimerFire();
    EXPECT_EQ(ranAdded, 0);

    g_pEventLoopManager->onTimerFire();
    EXPECT_EQ(ranAdded, 1);
}
