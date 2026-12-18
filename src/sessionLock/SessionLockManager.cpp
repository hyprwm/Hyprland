#include "SessionLockManager.hpp"
#include "../animation/AnimationManager.hpp"
#include "../Compositor.hpp"
#include "../config/ConfigValue.hpp"
#include "../config/shared/animation/AnimationTree.hpp"
#include "../protocols/FractionalScale.hpp"
#include "../protocols/SessionLock.hpp"
#include "../render/Renderer.hpp"
#include "../desktop/state/FocusState.hpp"
#include "../desktop/view/SessionLock.hpp"
#include "../seat/SeatManager.hpp"
#include "../input/InputManager.hpp"
#include "../eventLoop/EventLoopManager.hpp"
#include "../state/MonitorState.hpp"
#include <algorithm>
#include <ranges>

using namespace SessionLock;

UP<CSessionLockManager>& SessionLock::mgr() {
    static UP<CSessionLockManager> p;
    return p;
}

SSessionLockSurface::SSessionLockSurface(SP<CSessionLockSurface> surface_) : surface(surface_) {
    pWlrSurface = surface->surface();

    listeners.map = surface_->m_events.map.listen([this] {
        mapped = true;

        SessionLock::mgr()->onLockscreenSurfaceMapped();

        Input::mgr()->simulateMouseMovement();

        const auto PMONITOR = State::monitorState()->query().id(iMonitorID).run();

        if (PMONITOR)
            Render::renderer()->damageMonitor(PMONITOR);
    });

    listeners.destroy = surface_->m_events.destroy.listen([this] {
        if (pWlrSurface == Desktop::focusState()->surface())
            Desktop::focusState()->resetSurfaceFocus();

        SessionLock::mgr()->removeSessionLockSurface(this);
    });

    listeners.commit = surface_->m_events.commit.listen([this] {
        const auto PMONITOR = State::monitorState()->query().id(iMonitorID).run();

        if (mapped && !Desktop::focusState()->surface())
            Input::mgr()->simulateMouseMovement();

        if (PMONITOR)
            Render::renderer()->damageMonitor(PMONITOR);
    });
}

CSessionLockManager::CSessionLockManager() {
    m_listeners.newLock = PROTO::sessionLock->m_events.newLock.listen([this](const auto& lock) { this->onNewSessionLock(lock); });

    Animation::mgr()->createAnimation(0.F, m_blurFade, Config::animationTree()->getAnimationPropertyConfig("fadeLockscreen"), AVARDAMAGE_NONE);
    m_blurFade->setUpdateCallback([](auto) {
        for (auto const& m : State::monitorState()->monitors())
            Render::renderer()->damageMonitor(m);
    });
}

bool CSessionLockManager::lockscreenBlurEnabled() {
    static auto PSESSIONLOCKXRAY = CConfigValue<Config::BOOL>("misc:session_lock_xray");
    static auto PSESSIONLOCKBLUR = CConfigValue<Config::BOOL>("misc:session_lock_blur");

    return *PSESSIONLOCKBLUR && *PSESSIONLOCKXRAY;
}

void CSessionLockManager::setBlurFadeGoal(float goal) {
    // without blur the fade is not visible, don't redraw every monitor for nothing
    if (!lockscreenBlurEnabled()) {
        m_blurFade->setValueAndWarp(goal);
        return;
    }

    *m_blurFade = goal;
}

void CSessionLockManager::onLockscreenSurfaceMapped() {
    setBlurFadeGoal(1.F);
}

float CSessionLockManager::blurFadeProgress() {
    return m_blurFade->value();
}

bool CSessionLockManager::blurFadedIn() {
    // curves can overshoot, so reaching 1.F mid-animation doesn't mean it will stay there
    return !m_blurFade->isBeingAnimated() && m_blurFade->value() >= 1.F;
}

bool CSessionLockManager::blurFadingOut() {
    return !isSessionLocked() && lockscreenBlurEnabled() && m_blurFade->value() > 0.F;
}

void CSessionLockManager::onNewSessionLock(SP<CSessionLock> pLock) {
    static auto PALLOWRELOCK = CConfigValue<Config::BOOL>("misc:allow_session_lock_restore");

    if (PROTO::sessionLock->isLocked() && !*PALLOWRELOCK && Core::compositor()->m_startLockedCommand.empty()) {
        LOG(Log::DEBUG, "Cannot re-lock, misc:allow_session_lock_restore is disabled");
        pLock->sendDenied();
        return;
    }

    if (m_sessionLock && !clientLocked()) {
        // Not allowing to relock in case the old lock is still in a limbo
        LOG(Log::DEBUG, "Denying session lock, the current one is still in a limbo");
        pLock->sendDenied();
        return;
    }

    // the superseded lock must not be able to unlock the session anymore
    if (m_sessionLock && m_sessionLock->lock)
        m_sessionLock->lock->sendDenied();

    LOG(Log::DEBUG, "Session got locked by {:x}", (uintptr_t)pLock.get());

    // session was already locked (e.g. previous client died)
    if (PROTO::sessionLock->isLocked())
        m_blurFade->setValueAndWarp(1.F);

    m_sessionLock       = makeUnique<SSessionLock>();
    m_sessionLock->lock = pLock;
    m_sessionLock->lockTimer.reset();

    m_sessionLock->listeners.newSurface = pLock->m_events.newLockSurface.listen([this](const SP<CSessionLockSurface>& surface) {
        const auto PMONITOR = surface->monitor();

        const auto NEWSURFACE  = m_sessionLock->vSessionLockSurfaces.emplace_back(makeShared<SSessionLockSurface>(surface));
        NEWSURFACE->iMonitorID = PMONITOR->m_id;
        PROTO::fractional->sendScale(surface->surface(), PMONITOR->m_scale);

        NEWSURFACE->view = Desktop::View::CSessionLock::create(surface);
    });

    m_sessionLock->listeners.unlock = pLock->m_events.unlockAndDestroy.listen([this] {
        m_events.unlock.emit();

        setBlurFadeGoal(0.F);

        m_sessionLock.reset();
        Input::mgr()->refocus();

        for (auto const& m : State::monitorState()->monitors())
            Render::renderer()->damageMonitor(m);
    });

    m_sessionLock->listeners.destroy = pLock->m_events.destroyed.listen([this] {
        // if the client died without unlocking, the session is still locked
        if (!PROTO::sessionLock->isLocked())
            setBlurFadeGoal(0.F);

        m_sessionLock.reset();
        Desktop::focusState()->rawSurfaceFocus(nullptr);

        for (auto const& m : State::monitorState()->monitors())
            Render::renderer()->damageMonitor(m);
    });

    m_events.lock.emit();

    Desktop::focusState()->rawSurfaceFocus(nullptr);
    Seat::mgr()->setGrab(nullptr);

    const bool NOACTIVEMONS = std::ranges::all_of(State::monitorState()->monitors(), [](const auto& m) { return !m->m_enabled || !m->m_dpmsStatus; });

    if (NOACTIVEMONS) {
        // Normally the locked event is sent after each output rendered a lock screen frame.
        // When there are no active outputs, send it right away.
        // Nothing can be seen fading in, and the desktop must not be readable once an output comes back.
        m_blurFade->setValueAndWarp(1.F);
        m_sessionLock->lock->sendLocked();
        m_sessionLock->hasSentLocked = true;
        return;
    }

    m_sessionLock->sendLockedTimer = makeShared<EventLoop::CEventLoopTimer>(
        // Clients get sent the "locked" event after they submitted a lock frame for each output.
        // If they fail to do this, we send the "locked" event after a fixed amount of time here.
        // Previously we sent denied after this timeout, but that forcefully makes the client exit and the protocol doesn't require that anyways.
        std::chrono::seconds(5),
        [](auto, auto) {
            if (!SessionLock::mgr() || SessionLock::mgr()->clientLocked())
                return;

            if (!SessionLock::mgr()->m_sessionLock || !SessionLock::mgr()->m_sessionLock->lock)
                return;

            LOG(Log::WARN,
                "Sending locked after a 5 second timeout. This happens when we failed to render a lock frame from the client for every output. Lockdead frames may be shown.");
            // only report locked when the fade-in has finished
            SessionLock::mgr()->m_blurFade->setValueAndWarp(1.F);
            SessionLock::mgr()->m_sessionLock->lock->sendLocked();
            SessionLock::mgr()->m_sessionLock->hasSentLocked = true;
        },
        nullptr);

    EventLoop::mgr()->addTimer(m_sessionLock->sendLockedTimer);
}

void CSessionLockManager::removeSendLockedTimer() {
    if (!m_sessionLock || !m_sessionLock->sendLockedTimer)
        return;

    EventLoop::mgr()->removeTimer(m_sessionLock->sendLockedTimer);
    m_sessionLock->sendLockedTimer.reset();
}

bool CSessionLockManager::isSessionLocked() {
    return PROTO::sessionLock->isLocked();
}

WP<SSessionLockSurface> CSessionLockManager::getSessionLockSurfaceForMonitor(uint64_t id) {
    if (!m_sessionLock)
        return {};

    for (auto const& sls : m_sessionLock->vSessionLockSurfaces) {
        if (sls->iMonitorID == id) {
            if (sls->mapped)
                return sls;
            else
                return {};
        }
    }

    return {};
}

void CSessionLockManager::onLockscreenRenderedOnMonitor(uint64_t id) {
    if (!m_sessionLock || m_sessionLock->hasSentLocked)
        return;

    m_sessionLock->lockedMonitors.emplace(id);
    const bool LOCKED =
        std::ranges::all_of(State::monitorState()->monitors(), [this](auto m) { return !m->m_enabled || !m->m_dpmsStatus || m_sessionLock->lockedMonitors.contains(m->m_id); });

    if (LOCKED && m_sessionLock->lock->good()) {
        removeSendLockedTimer();
        m_sessionLock->lock->sendLocked();
        m_sessionLock->hasSentLocked = true;
    }
}

bool CSessionLockManager::isSurfaceSessionLock(SP<CWLSurfaceResource> pSurface) {
    // TODO: this has some edge cases when it's wrong (e.g. destroyed lock but not yet surfaces)
    // but can be easily fixed when I rewrite wlr_surface

    if (!m_sessionLock)
        return false;

    for (auto const& sls : m_sessionLock->vSessionLockSurfaces) {
        if (sls->surface->surface() == pSurface)
            return true;
    }

    return false;
}

bool CSessionLockManager::anySessionLockSurfacesPresent() {
    return m_sessionLock && std::ranges::any_of(m_sessionLock->vSessionLockSurfaces, [](const auto& surf) { return surf->mapped; });
}

void CSessionLockManager::removeSessionLockSurface(SSessionLockSurface* pSLS) {
    if (!m_sessionLock)
        return;

    std::erase_if(m_sessionLock->vSessionLockSurfaces, [&](const auto& other) { return pSLS == other.get(); });

    if (Desktop::focusState()->surface())
        return;

    for (auto const& sls : m_sessionLock->vSessionLockSurfaces) {
        if (!sls->mapped)
            continue;

        Desktop::focusState()->rawSurfaceFocus(sls->surface->surface());
        break;
    }
}

bool CSessionLockManager::clientLocked() {
    return m_sessionLock && m_sessionLock->hasSentLocked;
}

void CSessionLockManager::clearSessionLock() {
    m_events.unlock.emit();
    setBlurFadeGoal(0.F);
    m_sessionLock = {};
}

void CSessionLockManager::forceUnlock() {
    PROTO::sessionLock->forceUnlock();
    clearSessionLock();

    Desktop::focusState()->rawSurfaceFocus(nullptr);
    for (auto const& m : State::monitorState()->monitors())
        Render::renderer()->damageMonitor(m);

    Input::mgr()->refocus();
}

void CSessionLockManager::forceLock() {
    PROTO::sessionLock->forceLock();
    m_events.lock.emit();
}

bool CSessionLockManager::shallConsiderLockMissing() {
    if (!m_sessionLock)
        return true;

    static auto LOCKDEAD_SCREEN_DELAY = CConfigValue<Config::INTEGER>("misc:lockdead_screen_delay");

    return m_sessionLock->lockTimer.getMillis() > *LOCKDEAD_SCREEN_DELAY;
}
