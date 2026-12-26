#include "DragController.hpp"
#include "../../desktop/view/window/WindowEffectsController.hpp"
#include "../../desktop/view/window/WindowGroupMembership.hpp"
#include "../../desktop/view/window/WindowPresentation.hpp"

#include "../LayoutManager.hpp"
#include "../space/Space.hpp"
#include "../target/WindowTarget.hpp"

#include "../../seat/SeatManager.hpp"
#include "../../pointer/PointerManager.hpp"
#include "../../pointer/cursor/CursorShapeOverrideController.hpp"
#include "../../fullscreen/FullscreenController.hpp"
#include "../../desktop/state/FocusState.hpp"
#include "../../desktop/state/WindowState.hpp"
#include "../../desktop/view/Group.hpp"
#include "../../state/MonitorState.hpp"
#include "../../desktop/view/window/Window.hpp"
#include "../../desktop/state/ViewState.hpp"
#include "../../keybinds/Manager.hpp"

#include <hyprutils/utils/ScopeGuard.hpp>
#include <string_view>

using namespace Layout;
using namespace Layout::Supplementary;

static bool isResizeMode(eMouseBindMode mode) {
    return mode == MBIND_RESIZE || mode == MBIND_RESIZE_FORCE_RATIO || mode == MBIND_RESIZE_BLOCK_RATIO;
}

static std::string_view cursorForResizeEdge(eRectCorner edge) {
    if (edgeTop(edge) && edgeLeft(edge))
        return "nw-resize";
    if (edgeTop(edge) && edgeRight(edge))
        return "ne-resize";
    if (edgeBottom(edge) && edgeRight(edge))
        return "se-resize";
    if (edgeBottom(edge) && edgeLeft(edge))
        return "sw-resize";
    if (edgeTop(edge))
        return "n-resize";
    if (edgeBottom(edge))
        return "s-resize";
    if (edgeLeft(edge))
        return "w-resize";
    if (edgeRight(edge))
        return "e-resize";

    return "se-resize";
}

static void setClientResizingState(SP<ITarget> target, bool resizing) {
    if (!target || !target->window())
        return;

    target->window()->backend().setResizing(resizing);
}

SP<ITarget> CDragStateController::target() const {
    return m_target.lock();
}

eMouseBindMode CDragStateController::mode() const {
    return m_dragMode;
}

bool CDragStateController::wasDraggingWindow() const {
    return m_wasDraggingWindow;
}

bool CDragStateController::dragThresholdReached() const {
    return m_dragThresholdReached;
}

void CDragStateController::resetDragThresholdReached() {
    m_dragThresholdReached = false;
}

bool CDragStateController::draggingTiled() const {
    return m_draggingTiled;
}

bool CDragStateController::exclusiveDeviceGrab() const {
    return m_exclusiveDeviceGrab && !m_target.expired();
}

bool CDragStateController::updateDragWindow() {
    const auto  DRAGGINGTARGET = m_target.lock();
    const bool  WAS_FULLSCREEN = DRAGGINGTARGET->window() ? Fullscreen::controller()->isFullscreen(DRAGGINGTARGET->window()) : false;
    static auto PDRAGCENTER    = CConfigValue<Config::BOOL>("binds:drag_center_window");

    // geometry before we un-fullscreen / untile, needed to map the grab point onto the new window
    const CBox PRE_DRAG_BOX = DRAGGINGTARGET->position();

    // places the window under the cursor after its geometry changed. Without drag_center_window, the
    // grab point keeps its relative position: grabbing 80% across the fullscreen surface leaves the
    // cursor 80% across the restored window
    const auto MAPDRAGHOTSPOT = [this](const SP<ITarget>& target, const CBox& oldBox) {
        const auto MOUSECOORDS = Input::mgr()->getMouseCoordsInternal();
        const auto NEWSIZE     = target->position().size();
        const auto OLDSIZE     = oldBox.size();

        if (*PDRAGCENTER)
            m_dragHotspot = NEWSIZE / 2.F;
        else {
            const Vector2D REL = {OLDSIZE.x > 0 ? (MOUSECOORDS.x - oldBox.pos().x) / OLDSIZE.x : 0.5, OLDSIZE.y > 0 ? (MOUSECOORDS.y - oldBox.pos().y) / OLDSIZE.y : 0.5};

            m_dragHotspot = REL.clamp(Vector2D{0.F, 0.F}, Vector2D{1.F, 1.F}) * NEWSIZE;
        }

        target->setPositionGlobal(CBox{MOUSECOORDS - m_dragHotspot, NEWSIZE});
    };

    if (m_dragThresholdReached) {
        if (WAS_FULLSCREEN) {
            LOG(Log::DEBUG, "Dragging a fullscreen window");
            Fullscreen::controller()->setFullscreenMode(DRAGGINGTARGET->window(), Fullscreen::FSMODE_NONE);
        }

        const auto PWORKSPACE     = DRAGGINGTARGET->workspace();
        const auto DRAGGINGWINDOW = DRAGGINGTARGET->window();

        if (Fullscreen::controller()->hasFullscreen(PWORKSPACE) && (!DRAGGINGTARGET->floating() || !DRAGGINGWINDOW->isAllowedOverFullscreen())) {
            LOG(Log::DEBUG, "Rejecting drag on a fullscreen workspace. (window under fullscreen)");
            dragEnd();
            return true;
        }
    }

    m_draggingTiled                   = false;
    m_draggingWindowOriginalFloatSize = DRAGGINGTARGET->lastFloatingSize();

    if (WAS_FULLSCREEN && DRAGGINGTARGET->floating() && m_dragThresholdReached) {
        MAPDRAGHOTSPOT(DRAGGINGTARGET, PRE_DRAG_BOX);
    } else if (!DRAGGINGTARGET->floating() && m_dragMode == MBIND_MOVE) {
        Vector2D MINSIZE = DRAGGINGTARGET->minSize().value_or(Vector2D{MIN_WINDOW_SIZE, MIN_WINDOW_SIZE});
        DRAGGINGTARGET->rememberFloatingSize((DRAGGINGTARGET->position().size() * 0.8489).clamp(MINSIZE, Vector2D{}).floor());

        if (m_dragThresholdReached) {
            Layout::mgr()->changeFloatingMode(DRAGGINGTARGET);
            m_draggingTiled = true;

            MAPDRAGHOTSPOT(DRAGGINGTARGET, PRE_DRAG_BOX);
        }
    }

    const auto DRAG_ORIGINAL_BOX = DRAGGINGTARGET->position();

    m_beginDragXY              = Input::mgr()->getMouseCoordsInternal();
    m_beginDragUntransformedXY = Pointer::mgr()->untransformedPosition();
    m_beginDragPositionXY      = DRAG_ORIGINAL_BOX.pos();
    m_beginDragSizeXY          = DRAG_ORIGINAL_BOX.size();
    m_lastDragXY               = m_beginDragXY;
    m_dragHotspot              = m_beginDragXY - m_beginDragPositionXY;

    return false;
}

void CDragStateController::dragBegin(SP<ITarget> target, eMouseBindMode mode, std::optional<eRectCorner> forcedEdge, bool exclusiveDeviceGrab) {
    m_target              = target;
    m_dragMode            = mode;
    m_draggingTiled       = false;
    m_forcedGrabbedCorner = forcedEdge;
    m_exclusiveDeviceGrab = exclusiveDeviceGrab;
    m_grabbedCorner       = CORNER_NONE;

    const auto  DRAGGINGTARGET = m_target.lock();
    static auto PDRAGTHRESHOLD = CConfigValue<Config::INTEGER>("binds:drag_threshold");

    m_mouseMoveEventCount = 1;
    m_beginDragSizeXY     = Vector2D();

    // Window will be floating. Let's check if it's valid. It should be, but I don't like crashing.
    if (!validMapped(DRAGGINGTARGET->window())) {
        LOG(Log::ERR, "Dragging attempted on an invalid window (not mapped)");
        dragEnd();
        return;
    }

    if (!DRAGGINGTARGET->workspace()) {
        LOG(Log::ERR, "Dragging attempted on an invalid window (no workspace)");
        dragEnd();
        return;
    }

    // Try to pick up dragged window now if drag_threshold is disabled
    // or at least update dragging related variables for the cursors
    m_dragThresholdReached = *PDRAGTHRESHOLD <= 0;
    if (updateDragWindow())
        return;

    // get the grab corner
    static auto RESIZECORNER      = CConfigValue<Config::INTEGER>("general:resize_corner");
    static auto RESIZEEDGE_ENABLE = CConfigValue<Config::BOOL>("general:resize_edge");
    static auto RESIZEEDGE_DEPTH  = CConfigValue<Config::INTEGER>("general:resize_edge_depth");
    static auto RESIZEEDGE_WIDTH  = CConfigValue<Config::INTEGER>("general:resize_edge_width");

    const int   EDGE_DEPTH            = std::clamp(static_cast<int>(*RESIZEEDGE_DEPTH), 0, 50);
    const int   EDGE_WIDTH            = std::clamp(static_cast<int>(*RESIZEEDGE_WIDTH), 0, 100 - 2 * EDGE_DEPTH);
    const float EDGE_DEPTH_RATIO      = EDGE_DEPTH / 100.F;
    const float SELECTION_WIDTH_RATIO = EDGE_WIDTH / 200.F;
    const float EDGE_SELECTION_START  = 0.5F - SELECTION_WIDTH_RATIO;
    const float EDGE_SELECTION_END    = 0.5F + SELECTION_WIDTH_RATIO;

    if (m_forcedGrabbedCorner && *m_forcedGrabbedCorner != CORNER_NONE) {
        m_grabbedCorner = *m_forcedGrabbedCorner;
    } else if (*RESIZECORNER != 0 && *RESIZECORNER <= 8 && (*RESIZECORNER <= 4 || *RESIZEEDGE_ENABLE) && DRAGGINGTARGET->floating()) {
        switch (*RESIZECORNER) {
            case 1: m_grabbedCorner = CORNER_TOPLEFT; break;
            case 2: m_grabbedCorner = CORNER_TOPRIGHT; break;
            case 3: m_grabbedCorner = CORNER_BOTTOMRIGHT; break;
            case 4: m_grabbedCorner = CORNER_BOTTOMLEFT; break;
            case 5: m_grabbedCorner = CORNER_TOP; break;
            case 6: m_grabbedCorner = CORNER_RIGHT; break;
            case 7: m_grabbedCorner = CORNER_BOTTOM; break;
            case 8: m_grabbedCorner = CORNER_LEFT; break;
        }
    } else if (*RESIZEEDGE_ENABLE && m_beginDragXY.x < m_beginDragPositionXY.x + m_beginDragSizeXY.x * EDGE_DEPTH_RATIO &&
               m_beginDragXY.y > m_beginDragPositionXY.y + m_beginDragSizeXY.y * EDGE_SELECTION_START &&
               m_beginDragXY.y < m_beginDragPositionXY.y + m_beginDragSizeXY.y * EDGE_SELECTION_END) {
        m_grabbedCorner = CORNER_LEFT;
    } else if (*RESIZEEDGE_ENABLE && m_beginDragXY.x > m_beginDragPositionXY.x + m_beginDragSizeXY.x * (1.F - EDGE_DEPTH_RATIO) &&
               m_beginDragXY.y > m_beginDragPositionXY.y + m_beginDragSizeXY.y * EDGE_SELECTION_START &&
               m_beginDragXY.y < m_beginDragPositionXY.y + m_beginDragSizeXY.y * EDGE_SELECTION_END) {
        m_grabbedCorner = CORNER_RIGHT;
    } else if (*RESIZEEDGE_ENABLE && m_beginDragXY.y < m_beginDragPositionXY.y + m_beginDragSizeXY.y * EDGE_DEPTH_RATIO &&
               m_beginDragXY.x > m_beginDragPositionXY.x + m_beginDragSizeXY.x * EDGE_SELECTION_START &&
               m_beginDragXY.x < m_beginDragPositionXY.x + m_beginDragSizeXY.x * EDGE_SELECTION_END) {
        m_grabbedCorner = CORNER_TOP;
    } else if (*RESIZEEDGE_ENABLE && m_beginDragXY.y > m_beginDragPositionXY.y + m_beginDragSizeXY.y * (1.F - EDGE_DEPTH_RATIO) &&
               m_beginDragXY.x > m_beginDragPositionXY.x + m_beginDragSizeXY.x * EDGE_SELECTION_START &&
               m_beginDragXY.x < m_beginDragPositionXY.x + m_beginDragSizeXY.x * EDGE_SELECTION_END) {
        m_grabbedCorner = CORNER_BOTTOM;
    } else if (m_beginDragXY.x < m_beginDragPositionXY.x + m_beginDragSizeXY.x / 2.F) {
        if (m_beginDragXY.y < m_beginDragPositionXY.y + m_beginDragSizeXY.y / 2.F)
            m_grabbedCorner = CORNER_TOPLEFT;
        else
            m_grabbedCorner = CORNER_BOTTOMLEFT;
    } else {
        if (m_beginDragXY.y < m_beginDragPositionXY.y + m_beginDragSizeXY.y / 2.F)
            m_grabbedCorner = CORNER_TOPRIGHT;
        else
            m_grabbedCorner = CORNER_BOTTOMRIGHT;
    }
    if (m_grabbedCorner != CORNER_NONE)
        Pointer::Cursor::overrideController()->setOverride(std::string{cursorForResizeEdge(m_grabbedCorner)}, Pointer::Cursor::CURSOR_OVERRIDE_SPECIAL_ACTION);

    if (!isResizeMode(m_dragMode))
        Pointer::Cursor::overrideController()->setOverride("grabbing", Pointer::Cursor::CURSOR_OVERRIDE_SPECIAL_ACTION);

    if (m_exclusiveDeviceGrab)
        Seat::mgr()->setPointerFocus(nullptr, {});

    DRAGGINGTARGET->damageEntire();

    Keybinds::mgr()->shadowBinds();

    if (DRAGGINGTARGET->window()) {
        Desktop::focusState()->rawWindowFocus(DRAGGINGTARGET->window(), Desktop::FOCUS_REASON_DESKTOP_STATE_CHANGE);
        Desktop::windowState()->raise(DRAGGINGTARGET->window());
    }

    if (isResizeMode(m_dragMode))
        setClientResizingState(DRAGGINGTARGET, true);
}
bool CDragStateController::dragEnd() {
    auto draggingTarget = m_target.lock();

    if (!draggingTarget)
        return false;

    // Consume the last motion's deferred warp before drop handling can replace its geometry.
    if (const auto WINDOW = draggingTarget->window(); validMapped(WINDOW)) {
        if (const auto GROUP = WINDOW->grouping().group()) {
            const auto WINDOWS = GROUP->windows();
            for (const auto& member : WINDOWS) {
                if (const auto W = member.lock(); validMapped(W))
                    W->flushPendingGeometry();

                if (m_target.lock() != draggingTarget)
                    return true;
            }
        } else
            WINDOW->flushPendingGeometry();
    }

    if (m_target.lock() != draggingTarget)
        return true;

    Hyprutils::Utils::CScopeGuard notifyEnded([this] { m_events.ended.emit(); });

    m_mouseMoveEventCount = 1;

    if (!validMapped(draggingTarget->window())) {
        if (draggingTarget->window()) {
            Pointer::Cursor::overrideController()->unsetOverride(Pointer::Cursor::CURSOR_OVERRIDE_SPECIAL_ACTION);
            m_target.reset();
        }
        m_dragMode            = MBIND_INVALID;
        m_exclusiveDeviceGrab = false;
        m_forcedGrabbedCorner.reset();
        return true;
    }

    Pointer::Cursor::overrideController()->unsetOverride(Pointer::Cursor::CURSOR_OVERRIDE_SPECIAL_ACTION);
    m_target.reset();
    m_wasDraggingWindow = true;

    if (m_dragMode == MBIND_MOVE && draggingTarget->window()) {
        draggingTarget->damageEntire();

        const auto DRAGGING_WINDOW = draggingTarget->window();

        const auto MOUSECOORDS = Input::mgr()->getMouseCoordsInternal();
        PHLWINDOW  pWindow =
            Desktop::viewState()->hitTest().windowAt(MOUSECOORDS, Desktop::View::RESERVED_EXTENTS | Desktop::View::INPUT_EXTENTS | Desktop::View::ALLOW_FLOATING, DRAGGING_WINDOW);

        if (pWindow) {
            if (pWindow->presentation().checkInputOnDecorations(INPUT_TYPE_DRAG_END, MOUSECOORDS, DRAGGING_WINDOW)) {
                m_wasDraggingWindow   = false;
                m_dragMode            = MBIND_INVALID;
                m_exclusiveDeviceGrab = false;
                m_forcedGrabbedCorner.reset();
                return true;
            }

            const bool  FLOATEDINTOTILED = !pWindow->isFloating() && !m_draggingTiled;
            static auto PDRAGINTOGROUP   = CConfigValue<Config::INTEGER>("group:drag_into_group");

            if (pWindow->grouping().group() && DRAGGING_WINDOW->grouping().canBeGroupedInto(pWindow->grouping().group()) && *PDRAGINTOGROUP == 1 && !FLOATEDINTOTILED) {
                pWindow->grouping().group()->add(DRAGGING_WINDOW);
                // fix the draggingTarget, now it's DRAGGING_WINDOW
                draggingTarget = DRAGGING_WINDOW->windowTarget();
            }
        }
    }

    if (const auto W = draggingTarget->window(); W) {
        W->effects().resetMotionBlur();
        W->presentation().clearFloatingOffset();
    }

    if (m_draggingTiled) {
        // make sure to check if we are floating because drag into group could make us tiled already
        if (draggingTarget->floating())
            Layout::mgr()->changeFloatingMode(draggingTarget);

        draggingTarget->rememberFloatingSize(m_draggingWindowOriginalFloatSize);
    }

    draggingTarget->damageEntire();

    Layout::mgr()->setTargetGeom(draggingTarget->position(), draggingTarget);

    Desktop::focusState()->fullWindowFocus(draggingTarget->window(), Desktop::FOCUS_REASON_DESKTOP_STATE_CHANGE);

    m_wasDraggingWindow = false;
    if (isResizeMode(m_dragMode))
        setClientResizingState(draggingTarget, false);

    m_dragMode            = MBIND_INVALID;
    m_exclusiveDeviceGrab = false;
    m_draggingTiled       = false;
    m_forcedGrabbedCorner.reset();
    return true;
}

void CDragStateController::mouseMove(const Vector2D& mousePos) {
    if (m_target.expired())
        return;

    const auto  DRAGGINGTARGET = m_target.lock();
    static auto PDRAGTHRESHOLD = CConfigValue<Config::INTEGER>("binds:drag_threshold");

    // Window invalid or drag begin size 0,0 meaning we rejected it.
    if ((!validMapped(DRAGGINGTARGET->window()) || m_beginDragSizeXY == Vector2D())) {
        dragEnd();
        return;
    }

    // Yoink dragged window here instead if using drag_threshold and it has been reached
    if (*PDRAGTHRESHOLD > 0 && !m_dragThresholdReached) {
        if ((m_beginDragUntransformedXY.distanceSq(Pointer::mgr()->untransformedPosition()) <= std::pow(*PDRAGTHRESHOLD, 2) && m_beginDragXY == m_lastDragXY))
            return;
        m_dragThresholdReached = true;
        if (updateDragWindow())
            return;
        m_events.motion.emit();
    }

    static auto TIMER = std::chrono::steady_clock::now(), MSTIMER = TIMER;

    const auto  DELTA     = Vector2D(mousePos.x - m_beginDragXY.x, mousePos.y - m_beginDragXY.y);
    const auto  TICKDELTA = Vector2D(mousePos.x - m_lastDragXY.x, mousePos.y - m_lastDragXY.y);

    static auto SNAPENABLED = CConfigValue<Config::BOOL>("general:snap:enabled");

    const auto  TIMERDELTA    = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - TIMER).count();
    const auto  MSDELTA       = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - MSTIMER).count();
    const auto  MOSTHZMONITOR = State::monitorState()->mostHzMonitor();
    const auto  MSMONITOR     = 1000.0 / (MOSTHZMONITOR ? MOSTHZMONITOR->m_refreshRate : 60.0);
    static int  totalMs       = 0;
    bool        canSkipUpdate = true;

    MSTIMER = std::chrono::steady_clock::now();

    if (m_mouseMoveEventCount == 1)
        totalMs = 0;

    if (MSMONITOR > 16.0) {
        totalMs += MSDELTA < MSMONITOR ? MSDELTA : std::round(totalMs * 1.0 / m_mouseMoveEventCount);
        m_mouseMoveEventCount += 1;

        // check if time-window is enough to skip update on 60hz monitor
        canSkipUpdate = std::clamp(MSMONITOR - TIMERDELTA, 0.0, MSMONITOR) > totalMs * 1.0 / m_mouseMoveEventCount;
    }

    if ((abs(TICKDELTA.x) < 1.f && abs(TICKDELTA.y) < 1.f) || (TIMERDELTA < MSMONITOR && canSkipUpdate && (m_dragMode != MBIND_MOVE)))
        return;

    TIMER = std::chrono::steady_clock::now();

    m_lastDragXY = mousePos;

    DRAGGINGTARGET->damageEntire();

    const auto MOTIONWINDOW = DRAGGINGTARGET->window();
    const bool TRACKMOTION  = validMapped(MOTIONWINDOW);
    CBox       previousFull;

    if (TRACKMOTION)
        previousFull = MOTIONWINDOW->getFullWindowBoundingBox();

    if (m_dragMode == MBIND_MOVE) {

        Vector2D newPos  = mousePos - m_dragHotspot;
        Vector2D newSize = DRAGGINGTARGET->position().size();

        if (*SNAPENABLED && !m_draggingTiled)
            Layout::mgr()->performSnap(newPos, newSize, DRAGGINGTARGET, MBIND_MOVE, -1, m_beginDragSizeXY);

        newPos = newPos.round();

        DRAGGINGTARGET->setPositionGlobal({newPos, newSize});
        DRAGGINGTARGET->warpPositionSize();
    } else if (isResizeMode(m_dragMode)) {
        if (DRAGGINGTARGET->floating()) {

            Vector2D MINSIZE = DRAGGINGTARGET->minSize().value_or(Vector2D{MIN_WINDOW_SIZE, MIN_WINDOW_SIZE});
            Vector2D MAXSIZE = DRAGGINGTARGET->maxSize().value_or(Math::VECTOR2D_MAX);

            Vector2D newSize = m_beginDragSizeXY;
            Vector2D newPos  = m_beginDragPositionXY;

            if (edgeRight(m_grabbedCorner))
                newSize.x += DELTA.x;
            else if (edgeLeft(m_grabbedCorner))
                newSize.x -= DELTA.x;

            if (edgeBottom(m_grabbedCorner))
                newSize.y += DELTA.y;
            else if (edgeTop(m_grabbedCorner))
                newSize.y -= DELTA.y;

            eMouseBindMode mode = m_dragMode;
            if (DRAGGINGTARGET->window() && DRAGGINGTARGET->window()->m_ruleApplicator->keepAspectRatio().valueOrDefault() && mode != MBIND_RESIZE_BLOCK_RATIO)
                mode = MBIND_RESIZE_FORCE_RATIO;

            if (m_beginDragSizeXY.x >= 1 && m_beginDragSizeXY.y >= 1 && mode == MBIND_RESIZE_FORCE_RATIO) {

                const float RATIO = m_beginDragSizeXY.y / m_beginDragSizeXY.x;

                if (MINSIZE.x * RATIO > MINSIZE.y)
                    MINSIZE = Vector2D(MINSIZE.x, MINSIZE.x * RATIO);
                else
                    MINSIZE = Vector2D(MINSIZE.y / RATIO, MINSIZE.y);

                if (MAXSIZE.x * RATIO < MAXSIZE.y)
                    MAXSIZE = Vector2D(MAXSIZE.x, MAXSIZE.x * RATIO);
                else
                    MAXSIZE = Vector2D(MAXSIZE.y / RATIO, MAXSIZE.y);

                if (!edgeLeft(m_grabbedCorner) && !edgeRight(m_grabbedCorner)) {
                    newSize = Vector2D(newSize.y / RATIO, newSize.y);
                } else if (!edgeTop(m_grabbedCorner) && !edgeBottom(m_grabbedCorner)) {
                    newSize = Vector2D(newSize.x, newSize.x * RATIO);
                } else {
                    if (newSize.x * RATIO > newSize.y)
                        newSize = Vector2D(newSize.x, newSize.x * RATIO);
                    else
                        newSize = Vector2D(newSize.y / RATIO, newSize.y);
                }
            }

            newSize = newSize.clamp(MINSIZE, MAXSIZE);

            if (edgeLeft(m_grabbedCorner))
                newPos.x += (m_beginDragSizeXY - newSize).x;
            if (edgeTop(m_grabbedCorner))
                newPos.y += (m_beginDragSizeXY - newSize).y;

            if (*SNAPENABLED) {
                Layout::mgr()->performSnap(newPos, newSize, DRAGGINGTARGET, mode, m_grabbedCorner, m_beginDragSizeXY);
                newSize = newSize.clamp(MINSIZE, MAXSIZE);
            }

            CBox wb = {newPos, newSize};
            wb.round();

            DRAGGINGTARGET->setPositionGlobal(wb);
            DRAGGINGTARGET->warpPositionSize();
        } else {
            Layout::mgr()->resizeTarget(TICKDELTA, DRAGGINGTARGET, m_grabbedCorner);
            DRAGGINGTARGET->warpPositionSize();
        }
    }

    if (TRACKMOTION)
        MOTIONWINDOW->effects().onPositionUpdate(previousFull, MOTIONWINDOW->getFullWindowBoundingBox(), Desktop::View::WINDOW_UPDATE_MOUSE);

    // a moved target follows the cursor, a resized one its middle point
    const Vector2D REFPOINT = m_dragMode == MBIND_MOVE ? mousePos : DRAGGINGTARGET->position().middle();

    const auto     PMONITOR = State::monitorState()->query().vec(REFPOINT).run();

    if (PMONITOR && PMONITOR->m_activeWorkspace && DRAGGINGTARGET->floating() /* If we're resizing a tiled target, don't do this */) {
        const auto WS = PMONITOR->m_activeSpecialWorkspace ? PMONITOR->m_activeSpecialWorkspace : PMONITOR->m_activeWorkspace;
        DRAGGINGTARGET->assignToSpace(WS->space());
    }

    DRAGGINGTARGET->damageEntire();
    m_events.motion.emit();
}
