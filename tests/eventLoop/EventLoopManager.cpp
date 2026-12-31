#include <eventLoop/EventLoopManager.hpp>
#include <eventLoop/EventLoopTimer.hpp>

#include <wayland-server-core.h>

#include <gtest/gtest.h>

class CEventLoopManagerTest : public ::testing::Test {
  protected:
    void SetUp() override {
        m_display = wl_display_create();
        ASSERT_NE(m_display, nullptr);

        m_previousEventLoop = std::move(EventLoop::mgr());
        EventLoop::mgr()    = makeUnique<EventLoop::CEventLoopManager>(m_display, wl_display_get_event_loop(m_display));
    }

    void TearDown() override {
        EventLoop::mgr() = std::move(m_previousEventLoop);
        wl_display_destroy(m_display);
    }

    void dispatchIdle() {
        wl_event_loop_dispatch_idle(wl_display_get_event_loop(m_display));
    }

    wl_display*                      m_display = nullptr;
    UP<EventLoop::CEventLoopManager> m_previousEventLoop;
};

TEST_F(CEventLoopManagerTest, doLaterLockCancelsWhilePending) {
    bool ran  = false;
    auto lock = EventLoop::mgr()->doLaterLock([&ran] { ran = true; });

    lock.reset();
    dispatchIdle();

    EXPECT_FALSE(ran);
}

TEST_F(CEventLoopManagerTest, doLaterLockCancelsWithinRunningBatch) {
    bool                                 ranSecond = false;
    UP<EventLoop::SEventLoopDoLaterLock> secondLock;

    auto                                 firstLock = EventLoop::mgr()->doLaterLock([&secondLock] { secondLock.reset(); });
    secondLock                                     = EventLoop::mgr()->doLaterLock([&ranSecond] { ranSecond = true; });

    dispatchIdle();

    EXPECT_FALSE(ranSecond);
}

TEST_F(CEventLoopManagerTest, doLaterLockCanBeDroppedByItsOwnCallback) {
    bool                                 ran = false;
    UP<EventLoop::SEventLoopDoLaterLock> lock;

    lock = EventLoop::mgr()->doLaterLock([&] {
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

    auto owned   = makeShared<EventLoop::CEventLoopTimer>(EXPIRED, [&ranOwned](SP<EventLoop::CEventLoopTimer>, void*) { ++ranOwned; }, nullptr);
    auto dropped = makeShared<EventLoop::CEventLoopTimer>(EXPIRED, [&ranDropped](SP<EventLoop::CEventLoopTimer>, void*) { ++ranDropped; }, nullptr);

    EventLoop::mgr()->addTimer(owned);
    EventLoop::mgr()->addTimer(dropped);

    WP<EventLoop::CEventLoopTimer> weakDropped = dropped;
    dropped.reset();

    // the manager doesn't keep timers alive
    EXPECT_TRUE(weakDropped.expired());

    EventLoop::mgr()->onTimerFire();

    EXPECT_EQ(ranOwned, 1);
    EXPECT_EQ(ranDropped, 0);
}

TEST_F(CEventLoopManagerTest, removedTimerDoesNotFireInSamePass) {
    bool                           ranSecond = false;
    SP<EventLoop::CEventLoopTimer> second;

    auto first = makeShared<EventLoop::CEventLoopTimer>(EXPIRED, [&second](SP<EventLoop::CEventLoopTimer>, void*) { EventLoop::mgr()->removeTimer(second); }, nullptr);
    second     = makeShared<EventLoop::CEventLoopTimer>(EXPIRED, [&ranSecond](SP<EventLoop::CEventLoopTimer>, void*) { ranSecond = true; }, nullptr);

    EventLoop::mgr()->addTimer(first);
    EventLoop::mgr()->addTimer(second);
    EventLoop::mgr()->onTimerFire();

    EXPECT_FALSE(ranSecond);
}

TEST_F(CEventLoopManagerTest, timerCallbackMayDropItsOwner) {
    bool                           armedInCallback = true;
    SP<EventLoop::CEventLoopTimer> timer;

    timer = makeShared<EventLoop::CEventLoopTimer>(
        EXPIRED,
        [&](SP<EventLoop::CEventLoopTimer> self, void*) {
            timer.reset();
            armedInCallback = self->armed();
        },
        nullptr);

    EventLoop::mgr()->addTimer(timer);
    EventLoop::mgr()->onTimerFire();

    EXPECT_FALSE(timer);
    EXPECT_FALSE(armedInCallback);
}

TEST_F(CEventLoopManagerTest, timerAddedDuringFireRunsNextPass) {
    int                            ranAdded = 0;
    SP<EventLoop::CEventLoopTimer> added;

    auto                           adder = makeShared<EventLoop::CEventLoopTimer>(
        EXPIRED,
        [&](SP<EventLoop::CEventLoopTimer>, void*) {
            added = makeShared<EventLoop::CEventLoopTimer>(EXPIRED, [&ranAdded](SP<EventLoop::CEventLoopTimer>, void*) { ++ranAdded; }, nullptr);
            EventLoop::mgr()->addTimer(added);
        },
        nullptr);

    EventLoop::mgr()->addTimer(adder);

    EventLoop::mgr()->onTimerFire();
    EXPECT_EQ(ranAdded, 0);

    EventLoop::mgr()->onTimerFire();
    EXPECT_EQ(ranAdded, 1);
}
