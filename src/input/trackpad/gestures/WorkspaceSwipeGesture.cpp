#include "WorkspaceSwipeGesture.hpp"

#include "../../../state/workspace/State.hpp"
#include "../../../desktop/state/FocusState.hpp"
#include "../../../render/Renderer.hpp"

#include "../../UnifiedWorkspaceSwipeGesture.hpp"
#include "../../../desktop/view/window/Window.hpp"
#include "../../../sessionLock/SessionLockManager.hpp"

CWorkspaceSwipeGesture::~CWorkspaceSwipeGesture() {
    cancel();
}

void CWorkspaceSwipeGesture::cancel() {
    const auto SESSION = m_sessionID;
    m_sessionID        = 0;
    if (SESSION && Input::workspaceSwipe() && SESSION == Input::workspaceSwipe()->sessionID())
        Input::workspaceSwipe()->cancel();
}

void CWorkspaceSwipeGesture::begin(const ITrackpadGesture::STrackpadGestureBegin& e) {
    cancel();
    ITrackpadGesture::begin(e);

    static auto PSWIPENEW = CConfigValue<Config::BOOL>("gestures:workspace_swipe_create_new");

    if (SessionLock::mgr()->isSessionLocked() || Input::workspaceSwipe()->isGestureInProgress())
        return;

    const auto MONITOR = Desktop::focusState()->monitor();
    if (!MONITOR)
        return;

    int onMonitor = 0;
    for (auto const& w : State::Workspace::state()->workspaces()) {
        if (w->m_monitor == MONITOR && w->type() != Workspace::eWorkspaceType::SPECIAL)
            onMonitor++;
    }

    if (onMonitor < 2 && !*PSWIPENEW)
        return; // disallow swiping when there's 1 workspace on a monitor

    if (Input::workspaceSwipe()->begin(MONITOR))
        m_sessionID = Input::workspaceSwipe()->sessionID();
}

void CWorkspaceSwipeGesture::update(const ITrackpadGesture::STrackpadGestureUpdate& e) {
    if (!m_sessionID || m_sessionID != Input::workspaceSwipe()->sessionID())
        return;

    const float  DELTA = distance(e);

    static auto  PSWIPEINVR = CConfigValue<Config::BOOL>("gestures:workspace_swipe_invert");

    const double D = Input::workspaceSwipe()->m_delta + (*PSWIPEINVR ? -DELTA : DELTA);
    Input::workspaceSwipe()->update(D);
}

void CWorkspaceSwipeGesture::end(const ITrackpadGesture::STrackpadGestureEnd& e) {
    const auto SESSION = m_sessionID;
    m_sessionID        = 0;
    if (!SESSION || SESSION != Input::workspaceSwipe()->sessionID())
        return;

    Input::workspaceSwipe()->end();
}

bool CWorkspaceSwipeGesture::isDirectionSensitive() {
    return true;
}
