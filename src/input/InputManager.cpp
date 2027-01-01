#include "InputManager.hpp"
#include "../desktop/view/window/WindowPresentation.hpp"
#include "../Compositor.hpp"
#include <aquamarine/output/Output.hpp>
#include <cstdint>
#include <hyprutils/math/Vector2D.hpp>
#include <optional>
#include <ranges>
#include <algorithm>
#include "../config/ConfigValue.hpp"
#include "../actions/Actions.hpp"
#include "../config/ConfigManager.hpp"

#include "../desktop/view/WLSurface.hpp"
#include "../desktop/view/LayerSurface.hpp"
#include "../desktop/state/FocusState.hpp"
#include "../desktop/state/WindowState.hpp"
#include "../protocols/CursorShape.hpp"
#include "../protocols/IdleInhibit.hpp"
#include "../protocols/RelativePointer.hpp"
#include "../protocols/PointerConstraints.hpp"
#include "../protocols/PointerGestures.hpp"
#include "../protocols/IdleNotify.hpp"
#include "../protocols/SessionLock.hpp"
#include "../protocols/InputMethodV2.hpp"
#include "../protocols/VirtualKeyboard.hpp"
#include "../protocols/VirtualPointer.hpp"
#include "../protocols/LayerShell.hpp"
#include "../protocols/core/Seat.hpp"
#include "../protocols/core/DataDevice.hpp"
#include "../protocols/core/Compositor.hpp"
#include "../protocols/InputCapture.hpp"
#include "../hotkeys/Manager.hpp"

#include "../devices/Mouse.hpp"
#include "../devices/VirtualPointer.hpp"
#include "../devices/Keyboard.hpp"
#include "../devices/VirtualKeyboard.hpp"
#include "../devices/TouchDevice.hpp"

#include "../pointer/PointerManager.hpp"
#include "../pointer/PointerController.hpp"
#include "../seat/SeatManager.hpp"
#include "../keybinds/Manager.hpp"
#include "../keybinds/Resolver.hpp"
#include "../fullscreen/FullscreenController.hpp"

#include "../ipc/s2/S2.hpp"
#include "../permissions/DynamicPermissionManager.hpp"
#include "../state/MonitorState.hpp"
#include "../state/MonitorLayoutController.hpp"

#include "../helpers/time/Time.hpp"
#include "../helpers/MiscFunctions.hpp"

#include "../layout/LayoutManager.hpp"

#include "../event/EventBus.hpp"

#include "../render/decorations/DecorationPositioner.hpp"
#include "desktop/DesktopTypes.hpp"
#include "trackpad/TrackpadGestures.hpp"
#include "../pointer/cursor/CursorShapeOverrideController.hpp"
#include "../desktop/view/window/Window.hpp"
#include "../output/Damage.hpp"
#include "../pointer/cursor/CursorVisibilityController.hpp"
#include "DeviceConfig.hpp"

#include <aquamarine/input/Input.hpp>
#include <hyprutils/string/VarList.hpp>
#include <hyprutils/string/VarList2.hpp>

using namespace Hyprutils::String;

using namespace Input;

UP<CInputManager>& Input::mgr() {
    static UP<CInputManager> p;
    return p;
}

CInputManager::CInputManager() {
    m_listeners.setCursorShape = PROTO::cursorShape->m_events.setShape.listen([this](const CCursorShapeProtocol::SSetShapeEvent& event) {
        if (!Seat::mgr()->state().pointerFocusResource)
            return;

        if (wl_resource_get_client(event.pMgr->resource()) != Seat::mgr()->state().pointerFocusResource->client())
            return;

        LOG(Log::DEBUG, "cursorImage request: shape {} -> {}", sc<uint32_t>(event.shape), event.shapeName);

        m_cursorSurfaceInfo.wlSurface->unassign();
        m_cursorSurfaceInfo.vHotspot = {};
        m_cursorSurfaceInfo.name     = event.shapeName;
        m_cursorSurfaceInfo.hidden   = false;

        if (!cursorImageUnlocked())
            return;

        Pointer::Cursor::visibility()->requestFromName(m_cursorSurfaceInfo.name);
    });

    m_listeners.newIdleInhibitor = PROTO::idleInhibit->m_events.newIdleInhibitor.listen([this](const auto& data) { newIdleInhibitor(data); });

    m_listeners.newVirtualKeyboard = PROTO::virtualKeyboard->m_events.newKeyboard.listen([this](const auto& keyboard) {
        newVirtualKeyboard(keyboard);
        updateCapabilities();
    });

    m_listeners.newVirtualMouse = PROTO::virtualPointer->m_events.newPointer.listen([this](const auto& mouse) {
        newVirtualMouse(mouse);
        updateCapabilities();
    });

    m_listeners.setCursor = Seat::mgr()->m_events.setCursor.listen([this](const auto& event) { processMouseRequest(event); });

    m_listeners.overrideChanged = Pointer::Cursor::overrideController()->m_events.overrideChanged.listen([this](const std::string& shape) {
        if (shape.empty()) {
            m_cursorImageOverridden = false;
            restoreCursorIcon();
            return;
        }

        m_cursorImageOverridden = true;
        Pointer::Cursor::visibility()->requestFromName(shape);
    });

    m_cursorSurfaceInfo.wlSurface = Desktop::View::CWLSurface::create();
    m_pointerConstraints.init();
}

CInputManager::~CInputManager() {
    m_keyboards.clear();
    m_pointers.clear();
    m_touches.clear();
    m_tablets.clear();
    m_tabletTools.clear();
    m_tabletPads.clear();
    m_idleInhibitors.clear();
    m_switches.clear();
}

void CInputManager::onMouseMoved(IPointer::SMotionEvent e) {
    static auto PNOACCEL = CConfigValue<Config::BOOL>("input:force_no_accel");

    Vector2D    delta   = e.delta;
    Vector2D    unaccel = e.unaccel;

    if (e.device) {
        if (e.device->m_isTouchpad) {
            if (e.device->m_flipX) {
                delta.x   = -delta.x;
                unaccel.x = -unaccel.x;
            }
            if (e.device->m_flipY) {
                delta.y   = -delta.y;
                unaccel.y = -unaccel.y;
            }
        }
    }

    const auto DELTA = *PNOACCEL == 1 ? unaccel : delta;

    if (e.mouse)
        recheckMouseWarpOnMouseInput();

    // an interactive move or resize is an exclusive grab, so don't feed relative motion to the window being
    // dragged. a pointer-locked game would otherwise pan its camera from the drag itself.
    if (!Layout::mgr()->dragController()->target())
        PROTO::relativePointer->sendRelativeMotion(sc<uint64_t>(e.timeMs) * 1000, delta, unaccel);
    Pointer::mgr()->move(DELTA);

    if (PROTO::inputCapture->isCaptured())
        return;

    mouseMoveUnified(e.timeMs, (e.mouse ? eMouseMoveFlags::MOUSE_MOVE_MOUSE_INPUT : eMouseMoveFlags::MOUSE_MOVE_NONE));

    m_lastCursorMovement.reset();

    m_lastInputTouch  = false;
    m_lastInputTablet = false;

    if (e.mouse)
        m_lastMousePos = Pointer::mgr()->untransformedPosition();

    Seat::mgr()->sendPointerFrame();
}

void CInputManager::onMouseWarp(IPointer::SMotionAbsoluteEvent e) {
    if (e.mouse)
        recheckMouseWarpOnMouseInput();

    Pointer::mgr()->warpAbsolute(e.absolute, e.device, e.output);

    mouseMoveUnified(e.timeMs, (e.mouse ? eMouseMoveFlags::MOUSE_MOVE_MOUSE_INPUT : eMouseMoveFlags::MOUSE_MOVE_NONE));

    m_lastCursorMovement.reset();

    m_lastInputTouch  = false;
    m_lastInputTablet = false;

    if (e.mouse)
        m_lastMousePos = Pointer::mgr()->untransformedPosition();

    Seat::mgr()->sendPointerFrame();
}

void CInputManager::simulateMouseMovement() {
    // force the mouseMoveUnified to report without making this a refocus (no focus change will occur)
    mouseMoveUnified(Time::millis(Time::steadyNow()), eMouseMoveFlags::MOUSE_MOVE_SIMULATED);
    Seat::mgr()->sendPointerFrame();
}

void CInputManager::resetEmptyFocusCursor() {
    m_emptyFocusCursorSet = false;
}

void CInputManager::addExclusiveKeyboardLayer(const PHLLSREF& ls) {
    m_exclusiveKeyboardLSes.emplace_back(ls);
}

void CInputManager::removeExclusiveKeyboardLayer(const PHLLSREF& ls) {
    std::erase_if(m_exclusiveKeyboardLSes, [&ls](const auto& other) { return !other || other == ls; });
}

bool CInputManager::hasExclusiveKeyboardLayer() const {
    return !m_exclusiveKeyboardLSes.empty();
}

void CInputManager::sendMotionEventsToFocused() {
    if (!Desktop::focusState()->surface() || isConstrained())
        return;

    const auto POINTERSURF = Seat::mgr()->state().pointerFocus.lock();
    if (POINTERSURF) {
        const auto POINTERHLSURF = Desktop::View::CWLSurface::fromResource(POINTERSURF);

        // Keep pointer focus on desktop components such as bars or popups that are
        // currently under the cursor. Keyboard focus changes should not steal it.
        if (POINTERHLSURF && (!POINTERHLSURF->view() || POINTERHLSURF->view()->type() != Desktop::View::VIEW_TYPE_WINDOW))
            return;
    }

    const auto SURF = Desktop::focusState()->surface();

    if (!SURF)
        return;

    const auto HLSurf = Desktop::View::CWLSurface::fromResource(SURF);

    if (!HLSurf || !HLSurf->view())
        return;

    const auto VIEW = HLSurf->view();

    if (!VIEW->mapped() || !VIEW->acceptsInput())
        return;

    const auto BOX = HLSurf->getSurfaceBoxGlobal();

    if (!BOX)
        return;

    m_emptyFocusCursorSet = false;

    auto surface = SURF;
    auto local   = getMouseCoordsInternal().floor() - BOX->pos();
    if (const auto WINDOW = Desktop::View::CWindow::fromView(VIEW); WINDOW && !WINDOW->backend().isX11()) {
        Vector2D childLocal;
        if (const auto CHILD = Desktop::viewState()->hitTest().windowSurfaceAt(getMouseCoordsInternal().floor(), WINDOW, childLocal)) {
            surface = CHILD;
            local   = childLocal;
        }
    }

    Seat::mgr()->setPointerFocus(surface, local);
}

void CInputManager::mouseMoveUnified(const uint32_t time, const eMouseMoveFlags flag, const std::optional<Vector2D> overridePos) {

    const bool MOUSE_INPUT  = flag & eMouseMoveFlags::MOUSE_MOVE_MOUSE_INPUT;
    const bool POINTER_ONLY = flag & eMouseMoveFlags::MOUSE_MOVE_POINTER_ONLY;
    const bool SIMULATED    = flag & eMouseMoveFlags::MOUSE_MOVE_SIMULATED;

    // it is assumed that force and disallow flags are passed at the same time

    // erstarr todo: maybe turn this into a force policy variable??
    const bool POINTER_REFOCUS_FORCE  = flag & eMouseMoveFlags::MOUSE_MOVE_POINTER_REFOCUS_FORCE;
    const bool KEYBOARD_REFOCUS_FORCE = flag & eMouseMoveFlags::MOUSE_MOVE_KEYBOARD_REFOCUS_FORCE;

    const bool POINTER_REFOCUS_FORCE_SOFT  = flag & eMouseMoveFlags::MOUSE_MOVE_POINTER_REFOCUS_FORCE_SOFT;
    const bool KEYBOARD_REFOCUS_FORCE_SOFT = flag & eMouseMoveFlags::MOUSE_MOVE_KEYBOARD_REFOCUS_FORCE_SOFT;

    const bool POINTER_REFOCUS_BAN  = flag & eMouseMoveFlags::MOUSE_MOVE_POINTER_REFOCUS_BAN;
    const bool KEYBOARD_REFOCUS_BAN = flag & eMouseMoveFlags::MOUSE_MOVE_KEYBOARD_REFOCUS_BAN;

    const bool FORCE_REFOCUS      = POINTER_REFOCUS_FORCE && KEYBOARD_REFOCUS_FORCE;
    const bool FORCE_REFOCUS_SOFT = POINTER_REFOCUS_FORCE_SOFT && KEYBOARD_REFOCUS_FORCE_SOFT;

    if (!POINTER_ONLY)
        m_lastInputMouse = MOUSE_INPUT;

    if (Core::compositor()->m_isShuttingDown)
        return;

    Vector2D const mouseCoords        = overridePos.value_or(getMouseCoordsInternal());
    auto const     MOUSECOORDSFLOORED = mouseCoords.floor();

    if ((!SIMULATED && MOUSECOORDSFLOORED == m_lastCursorPosFloored) && !FORCE_REFOCUS && !POINTER_ONLY)
        return;

    static auto PFOLLOWMOUSE          = CConfigValue<Config::INTEGER>("input:follow_mouse");
    static auto PFOLLOWMOUSETHRESHOLD = CConfigValue<Config::FLOAT>("input:follow_mouse_threshold");
    static auto PFOLLOWONDND          = CConfigValue<Config::BOOL>("misc:always_follow_on_dnd");
    static auto PMOUSEFOCUSMON        = CConfigValue<Config::BOOL>("misc:mouse_move_focuses_monitor");
    static auto PRESIZEONBORDER       = CConfigValue<Config::BOOL>("general:resize_on_border");
    static auto PRESIZECURSORICON     = CConfigValue<Config::BOOL>("general:hover_icon_on_border");

    const auto  FOLLOWMOUSE = *PFOLLOWONDND && PROTO::data->dndActive() ? 1 : *PFOLLOWMOUSE;

    if (!POINTER_ONLY) {
        m_foundSurfaceToFocus.reset();
        m_foundLsToFocus.reset();
        m_foundWindowToFocus.reset();
    }

    SP<CWLSurfaceResource> foundSurface;
    Vector2D               surfaceCoords;
    Vector2D               surfacePos = Vector2D(-1337, -1337);
    std::optional<CBox>    heldSurfaceBox;
    PHLWINDOW              pFoundWindow;
    PHLLS                  pFoundLayerSurface;
    const auto             FOCUS_REASON            = FORCE_REFOCUS ? Desktop::FOCUS_REASON_CLICK : Desktop::FOCUS_REASON_FFM;
    const auto             PREV_CURSOR_POS_FLOORED = m_lastCursorPosFloored;

    if (!POINTER_ONLY) {
        Event::SCallbackInfo info;
        Event::bus()->m_events.input.mouse.move.emit(MOUSECOORDSFLOORED, info);
        if (info.cancelled)
            return;

        m_lastCursorPosFloored = MOUSECOORDSFLOORED;
    }

    // use mouseCoords specifically in case touch sent overridePos, otherwise touch doesn't work on non-focused monitor
    const auto PMONITOR = isLocked() && Desktop::focusState()->monitor() ? Desktop::focusState()->monitor() : State::monitorState()->query().vec(mouseCoords).run();

    // this can happen if there are no displays hooked up to Hyprland
    if (PMONITOR == nullptr)
        return;

    const auto CURSOR_POSITION            = Pointer::mgr()->untransformedPosition();
    const auto CURSOR_MONITOR             = Pointer::mgr()->hasTransformers() ? State::monitorState()->query().vec(CURSOR_POSITION).run() : PMONITOR;
    const bool SKIP_CURSOR_FRAME_SCHEDULE = !CURSOR_MONITOR || CURSOR_MONITOR->shouldSkipScheduleFrameOnMouseEvent();
    const auto CURSOR_MONITOR_REF         = CURSOR_MONITOR ? CURSOR_MONITOR->m_self.lock() : nullptr;

    if (CURSOR_MONITOR && CURSOR_MONITOR->m_cursorZoom->value() != 1.f)
        Monitor::Damage::monitor(CURSOR_MONITOR);

    if (CURSOR_MONITOR && !CURSOR_MONITOR->m_solitaryClient.lock() && Pointer::Cursor::visibility()->shouldRender() && Pointer::mgr()->softwareLockedFor(CURSOR_MONITOR_REF) &&
        !SKIP_CURSOR_FRAME_SCHEDULE)
        CURSOR_MONITOR->scheduleFrame(Aquamarine::IOutput::AQ_SCHEDULE_CURSOR_MOVE);

    if (!POINTER_ONLY && m_pointerConstraints.apply(time, mouseCoords))
        return;

    if (!POINTER_ONLY && PMONITOR != Desktop::focusState()->monitor() && (*PMOUSEFOCUSMON || FORCE_REFOCUS) && m_forcedFocus.expired())
        Desktop::focusState()->rawMonitorFocus(PMONITOR);

    // IME popups essentially always exist on the top - they are transient,
    // and pretty much always need to be visible and accessible.
    if (!foundSurface) {
        auto popup = Input::mgr()->m_relay.popupFromCoords(mouseCoords);
        if (popup) {
            foundSurface = popup->getSurface();
            surfacePos   = popup->globalBox().pos();
        }
    }

    // check for windows that have focus priority like our permission popups
    if (!foundSurface) {
        pFoundWindow = Desktop::viewState()->hitTest().windowAt(mouseCoords, Desktop::View::FOCUS_PRIORITY);
        if (pFoundWindow)
            foundSurface = Desktop::viewState()->hitTest().windowSurfaceAt(mouseCoords, pFoundWindow, surfaceCoords);
    }

    if (!foundSurface && SessionLock::mgr()->isSessionLocked()) {

        // set keyboard focus on session lock surface regardless of layers
        const auto PSESSIONLOCKSURFACE = SessionLock::mgr()->getSessionLockSurfaceForMonitor(PMONITOR->m_id);
        const auto foundLockSurface    = PSESSIONLOCKSURFACE ? PSESSIONLOCKSURFACE->surface->surface() : nullptr;

        if (!POINTER_ONLY)
            Desktop::focusState()->rawSurfaceFocus(foundLockSurface);

        // search for interactable abovelock surfaces for pointer focus, or use session lock surface if not found
        for (auto& lsl : PMONITOR->m_layerSurfaceLayers | std::views::reverse) {
            foundSurface = Desktop::viewState()->hitTest().layerSurfaceAt(mouseCoords, &lsl, &surfaceCoords, &pFoundLayerSurface, true);

            if (foundSurface)
                break;
        }

        if (!foundSurface) {
            surfaceCoords = mouseCoords - PMONITOR->m_position;
            foundSurface  = foundLockSurface;
        }

        if (FORCE_REFOCUS) {
            m_foundLsToFocus      = pFoundLayerSurface;
            m_foundWindowToFocus  = pFoundWindow;
            m_foundSurfaceToFocus = foundSurface;
        }

        Seat::mgr()->setPointerFocus(foundSurface, surfaceCoords);
        if (!POINTER_ONLY && !m_pointerConstraints.apply(time, mouseCoords))
            Seat::mgr()->sendPointerMotion(time, surfaceCoords);

        return;
    }

    PHLWINDOW forcedFocusWindow = m_forcedFocus.lock();

    if (!forcedFocusWindow)
        forcedFocusWindow = Desktop::viewState()->query().forceFocus().runWindow();

    if (forcedFocusWindow && !foundSurface) {
        pFoundWindow = forcedFocusWindow;
        if (!pFoundWindow->backend().isX11())
            foundSurface = Desktop::viewState()->hitTest().windowSurfaceAt(mouseCoords, pFoundWindow, surfaceCoords);
        if (!foundSurface) {
            surfacePos   = pFoundWindow->position(Desktop::View::IGeometric::GEOMETRIC_CURRENT);
            foundSurface = pFoundWindow->wlSurface()->resource();
        }
    }

    // if we are holding a pointer button,
    // and we're not dnd-ing, don't refocus. Keep focus on last surface.
    if (!overridePos.has_value() && !PROTO::data->dndActive() && !m_currentlyHeldButtons.empty() && Desktop::focusState()->surface() &&
        Desktop::focusState()->surface()->m_mapped && Seat::mgr()->state().pointerFocus && !m_hardInput) {
        foundSurface = Seat::mgr()->state().pointerFocus.lock();

        // IME popups aren't desktop-like elements
        // TODO: make them.
        CInputPopup* foundPopup = m_relay.popupFromSurface(foundSurface);
        if (foundPopup) {
            surfacePos             = foundPopup->globalBox().pos();
            m_focusHeldByButtons   = true;
            m_refocusHeldByButtons = FORCE_REFOCUS;
        } else {
            auto HLSurface = Desktop::View::CWLSurface::fromResource(foundSurface);

            if (HLSurface) {
                const auto BOX = HLSurface->getSurfaceBoxGlobal();

                if (BOX) {
                    const auto PWINDOW = Desktop::View::CWindow::fromView(HLSurface->view());
                    const auto LS      = Desktop::View::CLayerSurface::fromView(HLSurface->view());
                    surfacePos         = BOX->pos();
                    heldSurfaceBox     = BOX;

                    if (PWINDOW && PWINDOW->acceptsInput())
                        pFoundWindow = PWINDOW;
                    else if (LS)
                        pFoundLayerSurface = LS;

                } else // reset foundSurface, find one normally
                    foundSurface = nullptr;
            } else // reset foundSurface, find one normally
                foundSurface = nullptr;
        }
    }

    if (!POINTER_ONLY)
        Layout::mgr()->moveMouse(getMouseCoordsInternal());

    if (Layout::mgr()->dragController()->exclusiveDeviceGrab()) {
        Seat::mgr()->setPointerFocus(nullptr, {});
        return;
    }

    if (!foundSurface)
        foundSurface = Desktop::viewState()->hitTest().layerPopupSurfaceAt(mouseCoords, PMONITOR, &surfaceCoords, &pFoundLayerSurface);

    // overlays are above fullscreen if exists
    if (!foundSurface)
        foundSurface =
            Desktop::viewState()->hitTest().layerSurfaceAt(mouseCoords, &PMONITOR->m_layerSurfaceLayers[ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY], &surfaceCoords, &pFoundLayerSurface);

    // top layers also if they are allowed to be. Even if they are not, we check with this order in case if they are (just ordering anyway)
    if (!foundSurface)
        foundSurface =
            Desktop::viewState()->hitTest().layerSurfaceAt(mouseCoords, &PMONITOR->m_layerSurfaceLayers[ZWLR_LAYER_SHELL_V1_LAYER_TOP], &surfaceCoords, &pFoundLayerSurface);

    // then, we check if the workspace has a FS window
    const auto PWORKSPACE = PMONITOR->getCurrentWorkspace();

    bool       windowIdealQueried = false;
    PHLWINDOW  pWindowIdeal;
    const auto getWindowIdeal = [&]() -> const PHLWINDOW& {
        if (!windowIdealQueried) {
            pWindowIdeal = Desktop::viewState()->hitTest().windowAt(
                mouseCoords, Desktop::View::RESERVED_EXTENTS | Desktop::View::INPUT_EXTENTS | Desktop::View::ALLOW_FLOATING | Desktop::View::FOLLOW_MOUSE_CHECK);
            windowIdealQueried = true;
        }

        return pWindowIdeal;
    };

    const bool HAS_EXCLUSIVE_FULLSCREEN =
        (Fullscreen::controller()->hasFullscreen(PWORKSPACE) && Fullscreen::controller()->getFullscreenModes(PWORKSPACE).internal == Fullscreen::FSMODE_FULLSCREEN) ||
        // Monitor only considers a window FS if it is FSMODE_FULLSCREEN
        Fullscreen::controller()->hasFullscreen(PMONITOR);

    if (HAS_EXCLUSIVE_FULLSCREEN) {
        const auto IS_LS_UNFOCUSABLE = pFoundLayerSurface &&
            (pFoundLayerSurface->m_layer < ZWLR_LAYER_SHELL_V1_LAYER_TOP ||
             (pFoundLayerSurface->m_layer == ZWLR_LAYER_SHELL_V1_LAYER_TOP && !(pFoundLayerSurface->m_flags & Desktop::View::LAYER_FLAG_ABOVE_FULLSCREEN)));

        if (IS_LS_UNFOCUSABLE) {
            foundSurface       = nullptr;
            pFoundLayerSurface = nullptr;

            pFoundWindow = Fullscreen::controller()->getFullscreenWindow(PWORKSPACE);

            if (!pFoundWindow) {
                return;
            }

            const auto& PWINDOWIDEAL = getWindowIdeal();
            if (PWINDOWIDEAL &&
                ((PWINDOWIDEAL->isFloating() && PWINDOWIDEAL->isAllowedOverFullscreen()) /* floating over fullscreen or pinned */
                 || (PMONITOR->m_activeSpecialWorkspace == PWINDOWIDEAL->m_workspace) /* on an open special workspace */))
                pFoundWindow = PWINDOWIDEAL;

            if (!pFoundWindow->backend().isX11()) {
                foundSurface = Desktop::viewState()->hitTest().windowSurfaceAt(mouseCoords, pFoundWindow, surfaceCoords);
                surfacePos   = Vector2D(-1337, -1337);
            } else {
                foundSurface = pFoundWindow->wlSurface()->resource();
                surfacePos   = pFoundWindow->position(Desktop::View::IGeometric::GEOMETRIC_CURRENT);
            }
        }
    }

    // then windows
    if (!foundSurface) {
        if (Fullscreen::controller()->hasFullscreen(PWORKSPACE) && Fullscreen::controller()->getFullscreenModes(PWORKSPACE).internal == Fullscreen::FSMODE_MAXIMIZED) {
            if (!foundSurface) {
                if (PMONITOR->m_activeSpecialWorkspace) {
                    const auto& PWINDOWIDEAL = getWindowIdeal();
                    if (pFoundWindow != PWINDOWIDEAL)
                        pFoundWindow = PWINDOWIDEAL;

                    if (pFoundWindow && !pFoundWindow->onSpecialWorkspace()) {
                        pFoundWindow = Fullscreen::controller()->getFullscreenWindow(PWORKSPACE);
                    }
                } else {
                    // if we have a maximized window, allow focusing on a bar or something if in reserved area.
                    if (State::monitorLayoutController()->isPointOnReservedArea(mouseCoords, PMONITOR)) {
                        foundSurface = Desktop::viewState()->hitTest().layerSurfaceAt(mouseCoords, &PMONITOR->m_layerSurfaceLayers[ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM],
                                                                                      &surfaceCoords, &pFoundLayerSurface);
                    }

                    if (!foundSurface) {
                        const auto& PWINDOWIDEAL = getWindowIdeal();
                        if (pFoundWindow != PWINDOWIDEAL)
                            pFoundWindow = PWINDOWIDEAL;

                        if (!(pFoundWindow && (pFoundWindow->isFloating() && pFoundWindow->isAllowedOverFullscreen())))
                            pFoundWindow = Fullscreen::controller()->getFullscreenWindow(PWORKSPACE);
                    }
                }
            }

        } else {
            const auto& PWINDOWIDEAL = getWindowIdeal();
            if (pFoundWindow != PWINDOWIDEAL)
                pFoundWindow = PWINDOWIDEAL;
        }

        if (pFoundWindow) {
            if (!pFoundWindow->backend().isX11()) {
                foundSurface = Desktop::viewState()->hitTest().windowSurfaceAt(mouseCoords, pFoundWindow, surfaceCoords);
                if (!foundSurface) {
                    foundSurface = pFoundWindow->wlSurface()->resource();
                    surfacePos   = pFoundWindow->position(Desktop::View::IGeometric::GEOMETRIC_CURRENT);
                }
            } else {
                foundSurface = pFoundWindow->wlSurface()->resource();
                surfacePos   = pFoundWindow->position(Desktop::View::IGeometric::GEOMETRIC_CURRENT);
            }
        }
    }

    // then surfaces below
    if (!foundSurface)
        foundSurface =
            Desktop::viewState()->hitTest().layerSurfaceAt(mouseCoords, &PMONITOR->m_layerSurfaceLayers[ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM], &surfaceCoords, &pFoundLayerSurface);

    if (!foundSurface)
        foundSurface =
            Desktop::viewState()->hitTest().layerSurfaceAt(mouseCoords, &PMONITOR->m_layerSurfaceLayers[ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND], &surfaceCoords, &pFoundLayerSurface);

    if (CURSOR_MONITOR && Pointer::mgr()->softwareLockedFor(CURSOR_MONITOR_REF) > 0 && !SKIP_CURSOR_FRAME_SCHEDULE)
        CURSOR_MONITOR->scheduleFrame(Aquamarine::IOutput::AQ_SCHEDULE_CURSOR_MOVE);

    // FIXME: This will be disabled during DnD operations because we do not exactly follow the spec
    // xdg-popup grabs should be keyboard-only, while they are absolute in our case...
    if (Seat::mgr()->m_seatGrab && !Seat::mgr()->m_seatGrab->accepts(foundSurface) && !PROTO::data->dndActive()) {
        if (!POINTER_ONLY && (m_hardInput || FORCE_REFOCUS)) {
            Seat::mgr()->setGrab(nullptr);
            return; // setGrab will refocus
        } else {
            // we need to grab the last surface.
            foundSurface       = Seat::mgr()->state().pointerFocus.lock();
            pFoundWindow       = nullptr;
            pFoundLayerSurface = nullptr;

            auto HLSurface = Desktop::View::CWLSurface::fromResource(foundSurface);

            if (HLSurface) {
                const auto BOX = HLSurface->getSurfaceBoxGlobal();

                if (BOX.has_value())
                    surfacePos = BOX->pos();
            }
        }
    }

    // now we handle surface/window pointer/kb focus/motion/...

    if (!foundSurface) {
        if (!m_emptyFocusCursorSet) {
            Pointer::Cursor::visibility()->requestFromName("left_ptr");
            m_emptyFocusCursorSet = true;
        }

        Seat::mgr()->setPointerFocus(nullptr, {});

        if (!POINTER_ONLY && (FORCE_REFOCUS || !Desktop::focusState()->window())) // if we are forcing a refocus, and we don't find a surface, clear the kb focus too
            Desktop::focusState()->rawWindowFocus(nullptr, FOCUS_REASON);

        return;
    }

    m_emptyFocusCursorSet = false;

    Vector2D surfaceLocal = (surfacePos == Vector2D(-1337, -1337)) ? surfaceCoords : (mouseCoords - surfacePos);

    if (pFoundWindow && pFoundWindow->backend().isX11()) {
        // a held button keeps the focus on this surface while the cursor may already be on another monitor (e.g. dragging),
        // and X11 lays monitors out differently, so map the cursor where it really is instead of extrapolating from the surface
        if (heldSurfaceBox && !heldSurfaceBox->containsPoint(mouseCoords))
            surfaceLocal = pFoundWindow->backend().globalToBuffer(mouseCoords, surfacePos);
        else // for x11 force scale zero
            surfaceLocal = pFoundWindow->backend().surfaceLocalToBuffer(surfaceLocal);
    }

    if (POINTER_ONLY) {
        Seat::mgr()->setPointerFocus(foundSurface, surfaceLocal);
        return;
    }

    bool allowMouseRefocus    = !POINTER_REFOCUS_BAN;
    bool allowKeyboardRefocus = !KEYBOARD_REFOCUS_BAN;

    if (!FORCE_REFOCUS && Desktop::focusState()->surface()) {
        const auto PLS = Desktop::viewState()->query().type(Desktop::View::VIEW_TYPE_LAYER_SURFACE).surface(Desktop::focusState()->surface()).runLayer();

        if (PLS && PLS->m_layerSurface->m_current.keyboardInteractivity == ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE)
            allowKeyboardRefocus = false;
    }

    // set the values for use
    if (FORCE_REFOCUS) {
        m_foundLsToFocus      = pFoundLayerSurface;
        m_foundWindowToFocus  = pFoundWindow;
        m_foundSurfaceToFocus = foundSurface;
    }

    if (Layout::mgr()->dragController()->target() && (!pFoundWindow || pFoundWindow->layoutTarget() != Layout::mgr()->dragController()->target())) {
        Seat::mgr()->setPointerFocus(foundSurface, surfaceLocal);
        if (!POINTER_ONLY && Seat::mgr()->state().pointerFocus == foundSurface && !m_pointerConstraints.apply(time, mouseCoords))
            Seat::mgr()->sendPointerMotion(time, surfaceLocal);
        return;
    }

    if (pFoundWindow && foundSurface == pFoundWindow->wlSurface()->resource() && !m_cursorImageOverridden)
        restoreCursorIconFor(pFoundWindow, mouseCoords);

    if (pFoundWindow) {

        m_lastPointerHitOnLS = false;

        // change cursor icon if hovering over border
        if (*PRESIZEONBORDER && *PRESIZECURSORICON && !Fullscreen::controller()->isFullscreen(pFoundWindow) && !pFoundWindow->hasPopupAt(mouseCoords))
            setCursorIconOnBorder(pFoundWindow);
        else
            clearBorderIcon();

        const bool FOLLOW_MOUSE_THRESHOLD_ENFORCING = (FOLLOWMOUSE != 0) && (*PFOLLOWMOUSETHRESHOLD > 0.0);

        if (pFoundWindow->m_ruleApplicator->noFollowMouse().valueOrDefault()) {
            allowMouseRefocus = POINTER_REFOCUS_FORCE;
            // if window has noFollowMouse window rule, it also gates keyboard focus on hover action (not just mouse focus)
            allowKeyboardRefocus = KEYBOARD_REFOCUS_FORCE;
        }

        const auto updatePointerFocusThresholdLimit = [&]() {
            if (!FOLLOW_MOUSE_THRESHOLD_ENFORCING) {
                m_mouseFocusCandidate = nullptr;
                m_mousePosDelta       = 0;
                return;
            }

            if (pFoundWindow == m_lastMouseFocus) {
                m_mouseFocusCandidate = nullptr;
                m_mousePosDelta       = 0;
            } else {
                // new candidate
                if (m_mouseFocusCandidate != pFoundWindow) {
                    m_mouseFocusCandidate = pFoundWindow;
                    m_mousePosDelta       = 0;
                }
                m_mousePosDelta += MOUSECOORDSFLOORED.distance(PREV_CURSOR_POS_FLOORED);
            }

            // force refocus must override all other focus gates for both mouse and kb focus
            allowMouseRefocus =
                (allowMouseRefocus && !POINTER_REFOCUS_BAN && (m_mouseFocusCandidate == pFoundWindow && m_mousePosDelta > *PFOLLOWMOUSETHRESHOLD)) || POINTER_REFOCUS_FORCE;
            // for mouse hover focus, keyboard focus is also to be gated with the same criteria as mouse focus at the least (it may have extra restrictions)
            allowKeyboardRefocus = (allowKeyboardRefocus && !KEYBOARD_REFOCUS_BAN && allowMouseRefocus) || KEYBOARD_REFOCUS_FORCE;
        };

        // If we are simulating mouse move, don't assume we went mouse to refocus the window/surface under it
        if (!SIMULATED || FORCE_REFOCUS_SOFT || FORCE_REFOCUS) {

            if ((FORCE_REFOCUS || FOLLOWMOUSE == 1)) {

                const bool focusChange = (m_lastMouseFocus.lock() != pFoundWindow || Desktop::focusState()->window() != pFoundWindow);

                updatePointerFocusThresholdLimit();

                // even if mouse and keyboard weren't in sync before, they will be synced in pFoundWindow

                if (allowKeyboardRefocus && allowMouseRefocus) {
                    // still need to change pointerFocus in follow_mouse = 0 and mover over layer, then hover back over window case
                    if (focusChange) {
                        Desktop::focusState()->rawWindowFocus(pFoundWindow, FOCUS_REASON, foundSurface);
                        m_lastMouseFocus = pFoundWindow;
                    }
                    Seat::mgr()->setPointerFocus(foundSurface, surfaceLocal);
                }

                if (Desktop::focusState()->surface() != foundSurface) {
                    if (allowKeyboardRefocus)
                        Desktop::focusState()->rawSurfaceFocus(foundSurface, pFoundWindow);
                    if (allowMouseRefocus) {
                        Seat::mgr()->setPointerFocus(foundSurface, surfaceLocal);
                        m_lastMouseFocus = pFoundWindow;
                    }
                }

                // fallback
                if (Seat::mgr()->state().keyboardFocus == nullptr)
                    Desktop::focusState()->rawWindowFocus(pFoundWindow, FOCUS_REASON, foundSurface);
            } else {

                if (FOLLOWMOUSE != 0) {
                    updatePointerFocusThresholdLimit();

                    if (allowMouseRefocus) {
                        Seat::mgr()->setPointerFocus(foundSurface, surfaceLocal);
                        m_lastMouseFocus = pFoundWindow;
                    }
                }

                if (Seat::mgr()->state().pointerFocus == foundSurface && !m_pointerConstraints.apply(time, mouseCoords))
                    Seat::mgr()->sendPointerMotion(time, surfaceLocal);

                return; // don't enter any new surfaces
            }
        }
    } else {

        if (pFoundLayerSurface)
            m_lastPointerHitOnLS = true;

        if (*PRESIZEONBORDER && *PRESIZECURSORICON && m_borderIconDirection != BORDERICON_NONE) {
            m_borderIconDirection = BORDERICON_NONE;
            clearBorderIcon();
        }

        if (pFoundLayerSurface && (pFoundLayerSurface->m_layerSurface->m_current.keyboardInteractivity != ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE) && FOLLOWMOUSE != 3 &&
            (allowKeyboardRefocus || pFoundLayerSurface->m_layerSurface->m_current.keyboardInteractivity == ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE)) {
            Desktop::focusState()->rawSurfaceFocus(foundSurface);
        }
    }

    if (!overridePos.has_value()) {
        if (allowMouseRefocus)
            Seat::mgr()->setPointerFocus(foundSurface, surfaceLocal);
        if ((allowMouseRefocus || Seat::mgr()->state().pointerFocus == foundSurface) && !m_pointerConstraints.apply(time, mouseCoords))
            Seat::mgr()->sendPointerMotion(time, surfaceLocal);
    }
}

void CInputManager::onMouseButton(IPointer::SButtonEvent e, SP<IPointer> mouse) {
    Event::SCallbackInfo info;
    Event::bus()->m_events.input.mouse.button.emit(e, info);
    if (info.cancelled)
        return;

    if (e.mouse)
        recheckMouseWarpOnMouseInput();

    PROTO::inputCapture->button(e.button, e.state);

    if (Hotkeys::mgr()->onButton(e, mouse)) {
        Keybinds::mgr()->onMouseEvent(e, mouse, PROTO::inputCapture->isCaptured());
        return;
    }

    if (PROTO::inputCapture->isCaptured()) {
        Keybinds::mgr()->onMouseEvent(e, mouse, true);
        if (e.state == WL_POINTER_BUTTON_STATE_RELEASED)
            std::erase_if(m_currentlyHeldButtons, [&](const auto& held) { return held.button == e.button && held.pointer.lock() == mouse; });
        return;
    }

    m_lastCursorMovement.reset();

    if (e.state == WL_POINTER_BUTTON_STATE_PRESSED) {
        m_currentlyHeldButtons.emplace_back(e.button, mouse);
    } else {
        if (std::ranges::find_if(m_currentlyHeldButtons, [&](const auto& held) { return held.button == e.button && held.pointer.lock() == mouse; }) ==
            m_currentlyHeldButtons.end()) {
            Keybinds::mgr()->onMouseEvent(e, mouse);
            return;
        }
        std::erase_if(m_currentlyHeldButtons, [&](const auto& held) { return held.button == e.button && held.pointer.lock() == mouse; });
    }

    switch (m_clickBehavior) {
        case CLICKMODE_DEFAULT: processMouseDownNormal(e, mouse); break;
        case CLICKMODE_KILL: processMouseDownKill(e); break;
        default: break;
    }

    if (m_focusHeldByButtons && m_currentlyHeldButtons.empty() && e.state == WL_POINTER_BUTTON_STATE_RELEASED) {
        if (m_refocusHeldByButtons)
            refocus();
        else
            simulateMouseMovement();

        m_focusHeldByButtons   = false;
        m_refocusHeldByButtons = false;
    }

    Seat::mgr()->sendPointerFrame();
}

void CInputManager::processMouseRequest(const Seat::CSeatManager::SSetCursorEvent& event) {
    LOG(Log::DEBUG, "cursorImage request: surface {:x}", rc<uintptr_t>(event.surf.get()));

    if (event.surf != m_cursorSurfaceInfo.wlSurface->resource()) {
        m_cursorSurfaceInfo.wlSurface->unassign();

        if (event.surf)
            m_cursorSurfaceInfo.wlSurface->assign(event.surf);
    }

    if (event.surf) {
        m_cursorSurfaceInfo.vHotspot = event.hotspot;
        m_cursorSurfaceInfo.hidden   = false;
    } else {
        m_cursorSurfaceInfo.vHotspot = {};
        m_cursorSurfaceInfo.hidden   = true;
    }

    m_cursorSurfaceInfo.name = "";

    if (!cursorImageUnlocked())
        return;

    Pointer::Cursor::visibility()->requestSurface(m_cursorSurfaceInfo.wlSurface, event.hotspot.x, event.hotspot.y);
}

void CInputManager::restoreCursorIcon() {
    const auto SURFACE   = Seat::mgr()->state().pointerFocus.lock();
    const auto HLSURFACE = Desktop::View::CWLSurface::fromResource(SURFACE);
    const auto WINDOW    = HLSURFACE ? Desktop::View::CWindow::fromView(HLSURFACE->view()) : nullptr;

    // popups and subsurfaces may extend past the window, and a constrained pointer always belongs to the app
    if (!WINDOW || WINDOW->wlSurface()->resource() != SURFACE || isConstrained()) {
        restoreCursorIconToApp();
        return;
    }

    restoreCursorIconFor(WINDOW, getMouseCoordsInternal());
}

void CInputManager::restoreCursorIconFor(PHLWINDOW window, const Vector2D& coords) {
    const auto BOX = window->getWindowMainSurfaceBox();

    // the app doesn't own the cursor over decorations
    if (VECNOTINRECT(coords, BOX.x, BOX.y, BOX.x + BOX.width, BOX.y + BOX.height))
        Pointer::Cursor::visibility()->requestFromName("left_ptr");
    else
        restoreCursorIconToApp();
}

void CInputManager::restoreCursorIconToApp() {
    if (m_cursorSurfaceInfo.hidden) {
        Pointer::Cursor::visibility()->requestSurface(nullptr, 0, 0);
        return;
    }

    if (m_cursorSurfaceInfo.name.empty()) {
        if (m_cursorSurfaceInfo.wlSurface->exists())
            Pointer::Cursor::visibility()->requestSurface(m_cursorSurfaceInfo.wlSurface, m_cursorSurfaceInfo.vHotspot.x, m_cursorSurfaceInfo.vHotspot.y);
    } else
        Pointer::Cursor::visibility()->requestFromName(m_cursorSurfaceInfo.name);
}

bool CInputManager::cursorImageUnlocked() {
    return !m_cursorImageOverridden;
}

eClickBehaviorMode CInputManager::getClickMode() {
    return m_clickBehavior;
}

void CInputManager::setClickMode(eClickBehaviorMode mode) {
    switch (mode) {
        case CLICKMODE_DEFAULT:
            LOG(Log::DEBUG, "SetClickMode: DEFAULT");
            m_clickBehavior = CLICKMODE_DEFAULT;
            Pointer::Cursor::visibility()->requestFromName("left_ptr", true);
            break;

        case CLICKMODE_KILL:
            LOG(Log::DEBUG, "SetClickMode: KILL");
            m_clickBehavior = CLICKMODE_KILL;

            // remove constraints
            Input::mgr()->unconstrainMouse();
            refocus();

            // set cursor
            Pointer::Cursor::overrideController()->setOverride("crosshair", Pointer::Cursor::CURSOR_OVERRIDE_SPECIAL_ACTION);
            break;
        default: break;
    }
}

void CInputManager::processMouseDownNormal(const IPointer::SButtonEvent& e, SP<IPointer> mouse) {

    // notify the keybind manager
    static auto PPASSMOUSE         = CConfigValue<Config::BOOL>("binds:pass_mouse_when_bound");
    const auto  PASS               = Keybinds::mgr()->onMouseEvent(e, mouse);
    static auto PFOLLOWMOUSE       = CConfigValue<Config::INTEGER>("input:follow_mouse");
    static auto PSWALLOWFOCUSCLICK = CConfigValue<Config::BOOL>("input:swallow_focus_click");
    static auto PRESIZEONBORDER    = CConfigValue<Config::BOOL>("general:resize_on_border");
    static auto PBORDERSIZE        = CConfigValue<Config::INTEGER>("general:border_size");
    static auto PBORDERGRABEXTEND  = CConfigValue<Config::INTEGER>("general:extend_border_grab_area");
    const auto  BORDER_GRAB_AREA   = *PRESIZEONBORDER ? *PBORDERSIZE + *PBORDERGRABEXTEND : 0;

    if (!PASS && !*PPASSMOUSE)
        return;

    const auto mouseCoords = Input::mgr()->getMouseCoordsInternal();
    const auto w           = Desktop::viewState()->hitTest().windowAt(mouseCoords, Desktop::View::ALLOW_FLOATING | Desktop::View::RESERVED_EXTENTS | Desktop::View::INPUT_EXTENTS);

    if (w && !m_lastPointerHitOnLS && !SessionLock::mgr()->isSessionLocked() && w->presentation().checkInputOnDecorations(INPUT_TYPE_BUTTON, mouseCoords, e))
        return;

    // clicking on border triggers resize
    // TODO detect click on LS properly
    if (*PRESIZEONBORDER && !SessionLock::mgr()->isSessionLocked() && !m_lastPointerHitOnLS && e.state == WL_POINTER_BUTTON_STATE_PRESSED &&
        (!w || !w->backend().traits().overrideRedirect)) {
        if (w && !Fullscreen::controller()->isFullscreen(w)) {
            const CBox real = w->geometricBox(Desktop::View::IGeometric::GEOMETRIC_CURRENT);
            const CBox grab = {real.x - BORDER_GRAB_AREA, real.y - BORDER_GRAB_AREA, real.width + 2 * BORDER_GRAB_AREA, real.height + 2 * BORDER_GRAB_AREA};

            if ((grab.containsPoint(mouseCoords) && (!real.containsPoint(mouseCoords) || w->presentation().isInCurvedCorner(mouseCoords.x, mouseCoords.y))) &&
                !w->hasPopupAt(mouseCoords)) {
                if (!Layout::mgr()->dragController()->target())
                    Layout::mgr()->beginDragTarget(w->layoutTarget(), MBIND_RESIZE);
                return;
            }
        }
    }

    switch (e.state) {
        case WL_POINTER_BUTTON_STATE_PRESSED: {
            if (*PFOLLOWMOUSE == 3) // don't refocus on full loose
                break;

            if ((Seat::mgr()->m_mouse.expired() || !isConstrained()) /* No constraints */
                && (w && Desktop::focusState()->window() != w) /* window should change */) {
                // a bit hacky
                // if we only pressed one button, allow us to refocus. m_lCurrentlyHeldButtons.size() > 0 will stick the focus
                if (m_currentlyHeldButtons.size() == 1) {
                    const auto COPY = m_currentlyHeldButtons;
                    m_currentlyHeldButtons.clear();
                    refocus();
                    m_currentlyHeldButtons = COPY;
                } else
                    refocus();

                if (*PSWALLOWFOCUSCLICK && Desktop::focusState()->window() == w)
                    m_swallowedFocusButtons.emplace_back(e.button, mouse);
            } else if (!w && Desktop::focusState()->window() && Desktop::focusState()->window()->m_monitor != State::monitorState()->query().vec(mouseCoords).run())
                Desktop::focusState()->rawWindowFocus(nullptr, Desktop::FOCUS_REASON_CLICK);

            // if clicked on a floating window make it top
            if (!Seat::mgr()->state().pointerFocus)
                break;

            auto HLSurf = Desktop::View::CWLSurface::fromResource(Seat::mgr()->state().pointerFocus.lock());

            // pointerFocus can target a surface without a Desktop::View (e.g. IME popups), so view() may be null.
            const auto PVIEW = HLSurf ? HLSurf->view() : nullptr;
            if (PVIEW && PVIEW->type() == Desktop::View::VIEW_TYPE_WINDOW)
                Desktop::windowState()->raise(dynamicPointerCast<Desktop::View::CWindow>(PVIEW));

            break;
        }
        case WL_POINTER_BUTTON_STATE_RELEASED: break;
    }

    bool swallowed = false;
    if (e.state == WL_POINTER_BUTTON_STATE_PRESSED)
        swallowed = std::ranges::any_of(m_swallowedFocusButtons, [&](const auto& b) { return b.button == e.button && b.pointer == mouse; });
    else
        swallowed = std::erase_if(m_swallowedFocusButtons, [&](const auto& b) { return b.button == e.button && b.pointer == mouse; });

    if (!swallowed) {
        // notify app if we didn't handle it
        Seat::mgr()->sendPointerButton(e.timeMs, e.button, e.state);
    }

    if (const auto PMON = State::monitorState()->query().vec(mouseCoords).run(); PMON != Desktop::focusState()->monitor() && PMON)
        Desktop::focusState()->rawMonitorFocus(PMON);

    if (Seat::mgr()->m_seatGrab && e.state == WL_POINTER_BUTTON_STATE_PRESSED) {
        m_hardInput = true;
        simulateMouseMovement();
        m_hardInput = false;
    }
}

void CInputManager::processMouseDownKill(const IPointer::SButtonEvent& e) {
    switch (e.state) {
        case WL_POINTER_BUTTON_STATE_PRESSED: {
            const auto PWINDOW =
                Desktop::viewState()->hitTest().windowAt(getMouseCoordsInternal(), Desktop::View::RESERVED_EXTENTS | Desktop::View::INPUT_EXTENTS | Desktop::View::ALLOW_FLOATING);

            if (!PWINDOW) {
                LOG(Log::ERR, "Cannot kill invalid window!");
                break;
            }

            IPC::Socket2::sock()->postEvent({.event = "kill", .data = std::format("{:x}", rc<uintptr_t>(PWINDOW.m_data))});
            Event::bus()->m_events.window.kill.emit(PWINDOW);

            // kill the mf
            kill(PWINDOW->backend().pid(), SIGKILL);
            break;
        }
        case WL_POINTER_BUTTON_STATE_RELEASED: break;
        default: break;
    }

    // reset click behavior mode
    m_clickBehavior = CLICKMODE_DEFAULT;
    Pointer::Cursor::overrideController()->unsetOverride(Pointer::Cursor::CURSOR_OVERRIDE_SPECIAL_ACTION);
}

void CInputManager::onMouseWheel(IPointer::SAxisEvent e, SP<IPointer> pointer) {
    static auto POFFWINDOWAXIS        = CConfigValue<Config::INTEGER>("input:off_window_axis_events");
    static auto PINPUTSCROLLFACTOR    = CConfigValue<Config::FLOAT>("input:scroll_factor");
    static auto PTOUCHPADSCROLLFACTOR = CConfigValue<Config::FLOAT>("input:touchpad:scroll_factor");
    static auto PEMULATEDISCRETE      = CConfigValue<Config::INTEGER>("input:emulate_discrete_scroll");
    static auto PFOLLOWMOUSE          = CConfigValue<Config::INTEGER>("input:follow_mouse");

    // some virtual pointers send smooth-only wheel events: synthesize the missing discrete value (15 smooth units per 120-unit detent)
    if (e.source == WL_POINTER_AXIS_SOURCE_WHEEL && e.deltaDiscrete == 0 && e.delta != 0)
        e.deltaDiscrete = std::round(e.delta * 8.0);

    const bool ISTOUCHPADSCROLL = e.source == WL_POINTER_AXIS_SOURCE_FINGER;
    auto       factor           = ISTOUCHPADSCROLL ? *PTOUCHPADSCROLLFACTOR : *PINPUTSCROLLFACTOR;

    if (pointer && pointer->m_scrollFactor.has_value())
        factor = *pointer->m_scrollFactor;

    Event::SCallbackInfo info;
    Event::bus()->m_events.input.mouse.axis.emit(e, info);
    if (info.cancelled)
        return;

    if (e.mouse)
        recheckMouseWarpOnMouseInput();

    if (e.source == WL_POINTER_AXIS_SOURCE_WHEEL)
        PROTO::inputCapture->axisValue120(e.axis, e.deltaDiscrete);
    else {
        PROTO::inputCapture->axis(e.axis, e.delta);
        if (e.delta == 0)
            PROTO::inputCapture->axisStop(e.axis);
    }
    PROTO::inputCapture->frame();

    Hotkeys::mgr()->onAxis();

    const bool BIND_PASSES = Keybinds::mgr()->onAxisEvent(e, pointer);
    bool       passEvent   = !PROTO::inputCapture->isCaptured() && BIND_PASSES;

    if (!passEvent)
        return;

    if (!m_lastPointerHitOnLS) {
        const auto MOUSECOORDS = Input::mgr()->getMouseCoordsInternal();
        const auto PWINDOW = Desktop::viewState()->hitTest().windowAt(MOUSECOORDS, Desktop::View::RESERVED_EXTENTS | Desktop::View::INPUT_EXTENTS | Desktop::View::ALLOW_FLOATING);

        if (PWINDOW) {
            if (PWINDOW->presentation().checkInputOnDecorations(INPUT_TYPE_AXIS, MOUSECOORDS, e))
                return;

            if (*POFFWINDOWAXIS != 1) {
                const auto BOX = PWINDOW->getWindowMainSurfaceBox();

                if (!BOX.containsPoint(MOUSECOORDS) && !PWINDOW->hasPopupAt(MOUSECOORDS)) {
                    if (*POFFWINDOWAXIS == 0)
                        return;

                    const auto TEMPCURX = std::clamp(MOUSECOORDS.x, BOX.x, BOX.x + BOX.w - 1);
                    const auto TEMPCURY = std::clamp(MOUSECOORDS.y, BOX.y, BOX.y + BOX.h - 1);

                    if (*POFFWINDOWAXIS == 3)
                        Pointer::pointerController()->warpTo({TEMPCURX, TEMPCURY}, true);

                    Seat::mgr()->sendPointerMotion(e.timeMs, Vector2D{TEMPCURX, TEMPCURY} - BOX.pos());
                    Seat::mgr()->sendPointerFrame();
                }
            }

            if (Seat::mgr()->state().pointerFocus) {
                const auto PCURRWINDOW = Desktop::viewState()->query().type(Desktop::View::VIEW_TYPE_WINDOW).surface(Seat::mgr()->state().pointerFocus.lock()).runWindow();

                if (*PFOLLOWMOUSE == 1 && PCURRWINDOW && PWINDOW != PCURRWINDOW)
                    simulateMouseMovement();
            }

            if (!ISTOUCHPADSCROLL && PWINDOW->isScrollMouseOverridden())
                factor = PWINDOW->getScrollMouse();
            else if (ISTOUCHPADSCROLL && PWINDOW->isScrollTouchpadOverridden())
                factor = PWINDOW->getScrollTouchpad();
        }
    }

    double discrete = (e.deltaDiscrete != 0) ? (factor * e.deltaDiscrete / std::abs(e.deltaDiscrete)) : 0;
    double delta    = e.delta * factor;

    if ((e.source == 0 && factor != 0) && ((*PEMULATEDISCRETE >= 1 && std::abs(e.deltaDiscrete) != 120) || *PEMULATEDISCRETE >= 2))
    // if an application supports v120, it should ignore discrete anyways
    {

        const int interval = factor != 0 ? std::round(120 * (1 / factor)) : 120;

        // reset the accumulator when timeout is reached or direction/axis has changed
        if (std::signbit(e.deltaDiscrete) != m_scrollWheelState.lastEventSign || e.axis != m_scrollWheelState.lastEventAxis ||
            e.timeMs - m_scrollWheelState.lastEventTime > 500 /* 500ms taken from libinput default timeout */) {

            m_scrollWheelState.accumulatedScroll = 0;
            // send 1 discrete on first event for responsiveness
            discrete = std::copysign(1, e.deltaDiscrete);
        } else
            discrete = 0;

        for (int ac = m_scrollWheelState.accumulatedScroll; ac >= interval; ac -= interval) {
            discrete += std::copysign(1, e.deltaDiscrete);
            m_scrollWheelState.accumulatedScroll -= interval;
        }

        m_scrollWheelState.lastEventSign = std::signbit(e.deltaDiscrete);
        m_scrollWheelState.lastEventAxis = e.axis;
        m_scrollWheelState.lastEventTime = e.timeMs;
        m_scrollWheelState.accumulatedScroll += std::abs(e.deltaDiscrete);

        delta = 15.0 * discrete * factor;
    }

    int32_t value120      = std::round(factor * e.deltaDiscrete);
    int32_t deltaDiscrete = std::abs(discrete) != 0 && std::abs(discrete) < 1 ? std::copysign(1, discrete) : std::round(discrete);

    // a negative factor inverts the deltas relative to the physical motion
    auto relativeDirection = e.relativeDirection;
    if (factor < 0)
        relativeDirection =
            relativeDirection == WL_POINTER_AXIS_RELATIVE_DIRECTION_IDENTICAL ? WL_POINTER_AXIS_RELATIVE_DIRECTION_INVERTED : WL_POINTER_AXIS_RELATIVE_DIRECTION_IDENTICAL;

    Seat::mgr()->sendPointerAxis(e.timeMs, e.axis, delta, deltaDiscrete, value120, e.source, relativeDirection);

    const bool deferPointerFrame = e.source == WL_POINTER_AXIS_SOURCE_FINGER || e.source == WL_POINTER_AXIS_SOURCE_CONTINUOUS;
    if (deferPointerFrame) {
        m_pointerAxisFramePending = true;
        return;
    }

    m_pointerAxisFramePending = false;
    Seat::mgr()->sendPointerFrame();
}

void CInputManager::onPointerFrame() {
    PROTO::inputCapture->frame();

    if (PROTO::inputCapture->isCaptured())
        return;

    if (!m_pointerAxisFramePending)
        return;

    m_pointerAxisFramePending = false;
    Seat::mgr()->sendPointerFrame();
}

Vector2D CInputManager::getMouseCoordsInternal() {
    return Pointer::mgr()->position();
}

void CInputManager::newKeyboard(SP<IKeyboard> keeb) {
    const auto PNEWKEYBOARD = m_keyboards.emplace_back(keeb);

    setupKeyboard(PNEWKEYBOARD);

    LOG(Log::DEBUG, "New keyboard created, pointers Hypr: {:x}", rc<uintptr_t>(PNEWKEYBOARD.get()));
}

void CInputManager::newKeyboard(SP<Aquamarine::IKeyboard> keyboard) {
    const auto PNEWKEYBOARD = m_keyboards.emplace_back(CKeyboard::create(keyboard));

    setupKeyboard(PNEWKEYBOARD);

    LOG(Log::DEBUG, "New keyboard created, pointers Hypr: {:x} and AQ: {:x}", rc<uintptr_t>(PNEWKEYBOARD.get()), rc<uintptr_t>(keyboard.get()));
}

void CInputManager::newVirtualKeyboard(SP<CVirtualKeyboardV1Resource> keyboard) {
    const auto PNEWKEYBOARD = m_keyboards.emplace_back(CVirtualKeyboard::create(keyboard));

    setupKeyboard(PNEWKEYBOARD);

    LOG(Log::DEBUG, "New virtual keyboard created at {:x}", rc<uintptr_t>(PNEWKEYBOARD.get()));
}

void CInputManager::setupKeyboard(SP<IKeyboard> keeb) {
    static auto PDPMS = CConfigValue<Config::BOOL>("misc:key_press_enables_dpms");

    registerHID(keeb, keeb->m_deviceName);

    keeb->m_events.destroy.listenStatic([this, keeb = keeb.get()] {
        auto PKEEB = keeb->m_self.lock();

        if (!PKEEB)
            return;

        destroyKeyboard(PKEEB);
        LOG(Log::DEBUG, "Destroyed keyboard {:x}", rc<uintptr_t>(keeb));
    });

    keeb->m_keyboardEvents.key.listenStatic([this, keeb = keeb.get()](const IKeyboard::SKeyEvent& event) {
        auto PKEEB = keeb->m_self.lock();

        onKeyboardKey(event, PKEEB);

        if (PKEEB->m_enabled)
            PROTO::idle->onActivity();

        if (PKEEB->m_enabled && *PDPMS && !Core::compositor()->m_dpmsStateOn) // NOLINTNEXTLINE
            Actions::dpms(Actions::TOGGLE_ACTION_ENABLE, std::nullopt);
    });

    keeb->m_keyboardEvents.modifiers.listenStatic([this, keeb = keeb.get()] {
        auto PKEEB = keeb->m_self.lock();

        onKeyboardMod(PKEEB);

        if (PKEEB->m_enabled)
            PROTO::idle->onActivity();

        if (PKEEB->m_enabled && *PDPMS && !Core::compositor()->m_dpmsStateOn) // NOLINTNEXTLINE
            Actions::dpms(Actions::TOGGLE_ACTION_ENABLE, std::nullopt);
    });

    keeb->m_keyboardEvents.keymap.listenStatic([keeb = keeb.get()] {
        auto       PKEEB  = keeb->m_self.lock();
        const auto LAYOUT = PKEEB->getActiveLayout();

        if (PKEEB == Seat::mgr()->m_keyboard) {
            Seat::mgr()->updateActiveKeyboardData();
            Keybinds::resolver()->clearKeycodeCache();
        }

        IPC::Socket2::sock()->postEvent({"activelayout", std::format("{},{}", PKEEB->m_hlName, LAYOUT)});
        Event::bus()->m_events.input.keyboard.layout.emit(PKEEB, LAYOUT);
    });

    disableAllKeyboards(false);

    DeviceConfig::applyKeyboard(keeb);

    Seat::mgr()->setKeyboard(keeb);

    keeb->updateLEDs();

    // in case m_lastFocus was set without a keyboard
    if (m_keyboards.size() == 1 && Desktop::focusState()->surface())
        Seat::mgr()->setKeyboardFocus(Desktop::focusState()->surface());
}

void CInputManager::setKeyboardLayout() {
    for (auto const& k : m_keyboards)
        DeviceConfig::applyKeyboard(k);

    Keybinds::mgr()->updateXKBTranslationState();
}

void CInputManager::newVirtualMouse(SP<CVirtualPointerV1Resource> mouse) {
    const auto PMOUSE = m_pointers.emplace_back(CVirtualPointer::create(mouse));

    setupMouse(PMOUSE);

    LOG(Log::DEBUG, "New virtual mouse created");
}

void CInputManager::newMouse(SP<IPointer> mouse) {
    m_pointers.emplace_back(mouse);

    setupMouse(mouse);

    LOG(Log::DEBUG, "New mouse created, pointer Hypr: {:x}", rc<uintptr_t>(mouse.get()));
}

void CInputManager::newMouse(SP<Aquamarine::IPointer> mouse) {
    const auto PMOUSE = m_pointers.emplace_back(CMouse::create(mouse));

    setupMouse(PMOUSE);

    LOG(Log::DEBUG, "New mouse created, pointer AQ: {:x}", rc<uintptr_t>(mouse.get()));
}

void CInputManager::setupMouse(SP<IPointer> mauz) {
    registerHID(mauz, mauz->m_deviceName);

    if (mauz->aq() && mauz->aq()->getLibinputHandle()) {
        const auto LIBINPUTDEV = mauz->aq()->getLibinputHandle();

        LOG(Log::DEBUG, "New mouse has libinput sens {:.2f} ({:.2f}) with accel profile {} ({})", libinput_device_config_accel_get_speed(LIBINPUTDEV),
            libinput_device_config_accel_get_default_speed(LIBINPUTDEV), sc<int>(libinput_device_config_accel_get_profile(LIBINPUTDEV)),
            sc<int>(libinput_device_config_accel_get_default_profile(LIBINPUTDEV)));
    }

    m_deviceEventRouter.attachPointer(mauz);

    mauz->m_connected = true;

    setPointerConfigs();

    mauz->m_events.destroy.listenStatic([this, PMOUSE = mauz.get()] { destroyPointer(PMOUSE->m_self.lock()); });

    Seat::mgr()->setMouse(mauz);

    m_lastCursorMovement.reset();
}

void CInputManager::setPointerConfigs() {
    for (auto const& m : m_pointers) {
        if (Config::mgr()->deviceConfigExists(m->m_hlName)) {
            const auto ENABLED = DeviceConfig::deviceEnabled(m->m_hlName);
            if (ENABLED && !m->m_connected) {
                m_deviceEventRouter.attachPointer(m);
                m->m_connected = true;
            } else if (!ENABLED && m->m_connected) {
                m_deviceEventRouter.detachPointer(m);
                m->m_connected = false;
            }
        }

        DeviceConfig::applyPointer(m);
    }
}

static void removeFromHIDs(WP<IHID> hid) {
    std::erase_if(Input::mgr()->m_hids, [hid](const auto& e) { return e.expired() || e == hid; });
    Input::mgr()->updateCapabilities();
}

bool CInputManager::anyHidHasCap(eHIDCapabilityType type) {
    return std::ranges::any_of(m_hids, [&type](const auto& hid) { return hid && (hid->getCapabilities() & type) != 0; });
}

void CInputManager::destroyKeyboard(SP<IKeyboard> pKeyboard) {
    LOG(Log::DEBUG, "Keyboard at {:x} removed", rc<uintptr_t>(pKeyboard.get()));

    Keybinds::mgr()->onDeviceRemoved(pKeyboard);
    Seat::mgr()->m_keyboardEventHandlers.onKeyboardRemoved(pKeyboard);
    std::erase_if(m_keyboards, [pKeyboard](const auto& other) { return other == pKeyboard; });

    if (!m_keyboards.empty()) {
        bool found = false;
        for (auto const& k : m_keyboards | std::views::reverse) {
            if (!k)
                continue;

            Seat::mgr()->setKeyboard(k);
            found = true;
            break;
        }

        if (!found)
            Seat::mgr()->setKeyboard(nullptr);
    } else
        Seat::mgr()->setKeyboard(nullptr);

    removeFromHIDs(pKeyboard);
}

void CInputManager::destroyPointer(SP<IPointer> mouse) {
    LOG(Log::DEBUG, "Pointer at {:x} removed", rc<uintptr_t>(mouse.get()));

    Keybinds::mgr()->onDeviceRemoved(mouse);
    for (auto it = m_currentlyHeldButtons.begin(); it != m_currentlyHeldButtons.end();) {
        if (it->pointer.lock() != mouse) {
            ++it;
            continue;
        }

        Seat::mgr()->sendPointerButton(Time::millis(Time::steadyNow()), it->button, WL_POINTER_BUTTON_STATE_RELEASED);
        it = m_currentlyHeldButtons.erase(it);
    }
    std::erase_if(m_pointers, [mouse](const auto& other) { return other == mouse; });
    std::erase_if(m_swallowedFocusButtons, [mouse](const auto& b) { return b.pointer == mouse; });

    Seat::mgr()->setMouse(!m_pointers.empty() ? m_pointers.front() : nullptr);

    if (!Seat::mgr()->m_mouse.expired())
        unconstrainMouse();

    removeFromHIDs(mouse);
}

void CInputManager::destroyTouchDevice(SP<ITouch> touch) {
    LOG(Log::DEBUG, "Touch device at {:x} removed", rc<uintptr_t>(touch.get()));

    std::erase_if(m_touches, [touch](const auto& other) { return other == touch; });

    removeFromHIDs(touch);
}

void CInputManager::destroyTablet(SP<CTablet> tablet) {
    LOG(Log::DEBUG, "Tablet device at {:x} removed", rc<uintptr_t>(tablet.get()));

    std::erase_if(m_tablets, [tablet](const auto& other) { return other == tablet; });

    removeFromHIDs(tablet);
}

void CInputManager::destroyTabletTool(SP<CTabletTool> tool) {
    LOG(Log::DEBUG, "Tablet tool at {:x} removed", rc<uintptr_t>(tool.get()));

    std::erase_if(m_tabletTools, [tool](const auto& other) { return other == tool; });

    removeFromHIDs(tool);
}

void CInputManager::destroyTabletPad(SP<CTabletPad> pad) {
    LOG(Log::DEBUG, "Tablet pad at {:x} removed", rc<uintptr_t>(pad.get()));

    std::erase_if(m_tabletPads, [pad](const auto& other) { return other == pad; });

    removeFromHIDs(pad);
}

void CInputManager::updateKeyboardsLeds(SP<IKeyboard> pKeyboard) {
    if (!pKeyboard || pKeyboard->isVirtual())
        return;

    std::optional<uint32_t> leds = pKeyboard->getLEDs();

    if (!leds.has_value())
        return;

    for (auto const& k : m_keyboards) {
        k->updateLEDs(leds.value());
    }
}

Input::ModifierMask CInputManager::xkbModsToHyprland(SP<IKeyboard> relative, uint32_t xkb) {
    auto getModState = [&xkb, &relative](const char* xkbModName) -> bool {
        auto IDX = xkb_keymap_mod_get_index(relative->m_xkbKeymap, xkbModName);

        if (IDX == XKB_MOD_INVALID)
            return false;

        return (xkb & (1 << IDX)) > 0;
    };

    Input::ModifierMask hl = Input::HL_MODIFIER_NONE;
    if (getModState(XKB_MOD_NAME_ALT))
        hl |= Input::HL_MODIFIER_ALT;
    if (getModState(XKB_MOD_NAME_CTRL))
        hl |= Input::HL_MODIFIER_CTRL;
    if (getModState(XKB_MOD_NAME_SHIFT))
        hl |= Input::HL_MODIFIER_SHIFT;
    if (getModState(XKB_MOD_NAME_CAPS))
        hl |= Input::HL_MODIFIER_CAPS;
    if (getModState(XKB_MOD_NAME_MOD2))
        hl |= Input::HL_MODIFIER_MOD2;
    if (getModState(XKB_MOD_NAME_MOD3))
        hl |= Input::HL_MODIFIER_MOD3;
    if (getModState(XKB_MOD_NAME_MOD4))
        hl |= Input::HL_MODIFIER_META;
    if (getModState(XKB_MOD_NAME_MOD5))
        hl |= Input::HL_MODIFIER_MOD5;

    return hl;
}

uint32_t CInputManager::hyprlandModsToXkb(SP<IKeyboard> relative, Input::ModifierMask mask) {
    uint32_t xkb = 0;

    auto     applyModState = [&xkb, &relative](const char* xkbModName) -> void {
        auto IDX = xkb_keymap_mod_get_index(relative->m_xkbKeymap, xkbModName);

        if (IDX == XKB_MOD_INVALID)
            return;

        xkb |= (sc<uint32_t>(1) << IDX);
    };

    if (mask & Input::HL_MODIFIER_ALT)
        applyModState(XKB_MOD_NAME_ALT);
    if (mask & Input::HL_MODIFIER_CTRL)
        applyModState(XKB_MOD_NAME_CTRL);
    if (mask & Input::HL_MODIFIER_SHIFT)
        applyModState(XKB_MOD_NAME_SHIFT);
    if (mask & Input::HL_MODIFIER_CAPS)
        applyModState(XKB_MOD_NAME_CAPS);
    if (mask & Input::HL_MODIFIER_MOD2)
        applyModState(XKB_MOD_NAME_MOD2);
    if (mask & Input::HL_MODIFIER_MOD3)
        applyModState(XKB_MOD_NAME_MOD3);
    if (mask & Input::HL_MODIFIER_META)
        applyModState(XKB_MOD_NAME_MOD4);
    if (mask & Input::HL_MODIFIER_MOD5)
        applyModState(XKB_MOD_NAME_MOD5);

    return xkb;
}

void CInputManager::onKeyboardKey(const IKeyboard::SKeyEvent& event, SP<IKeyboard> pKeyboard) {
    if (!pKeyboard->m_enabled || !pKeyboard->m_allowed)
        return;

    const bool           DISALLOWACTION = pKeyboard->isVirtual() && shouldIgnoreVirtualKeyboard(pKeyboard);

    const auto           IME    = m_relay.m_inputMethod.lock();
    const bool           HASIME = IME && IME->hasGrab();
    const bool           USEIME = HASIME && !DISALLOWACTION;

    Event::SCallbackInfo info;
    Event::bus()->m_events.input.keyboard.key.emit(event, info);
    if (info.cancelled)
        return;

    PROTO::inputCapture->key(event.keycode, event.state);

    bool passEvent = DISALLOWACTION && !PROTO::inputCapture->isCaptured();

    if (!DISALLOWACTION) {
        const bool HOTKEY_CONSUMED = Hotkeys::mgr()->onKey(event, pKeyboard);
        passEvent                  = Keybinds::mgr()->onKeyEvent(event, pKeyboard) && !HOTKEY_CONSUMED && !PROTO::inputCapture->isCaptured();
    }

    if (Seat::mgr()->m_keyboardEventHandlers.dispatch(event, pKeyboard, passEvent))
        return;

    if (!passEvent)
        return;

    auto state   = event.state;
    auto pressed = state == WL_KEYBOARD_KEY_STATE_PRESSED;

    // use merged keys states when sending to ime or when sending to seat with no ime
    // if passing from ime, send keys directly without merging
    if (USEIME || !HASIME) {
        const auto ANYPRESSED = shareKeyFromAllKBs(event.keycode, pressed);

        // do not turn released event into pressed event (when one keyboard has a key released but some
        // other keyboard still has the key pressed)
        // maybe we should keep track of pressed keys for inputs like m_pressed for seat outputs below,
        // to avoid duplicate pressed events, but this should work well enough
        if (!pressed && ANYPRESSED)
            return;

        pressed = ANYPRESSED;
        state   = pressed ? WL_KEYBOARD_KEY_STATE_PRESSED : WL_KEYBOARD_KEY_STATE_RELEASED;
    }

    if (USEIME) {
        IME->setKeyboard(pKeyboard);
        IME->sendKey(event.timeMs, event.keycode, state);
    } else {
        const auto CONTAINS = std::ranges::contains(m_pressed, event.keycode);

        if (CONTAINS && pressed)
            return;
        if (!CONTAINS && !pressed)
            return;

        if (CONTAINS)
            std::erase(m_pressed, event.keycode);
        else
            m_pressed.emplace_back(event.keycode);

        Seat::mgr()->setKeyboard(pKeyboard);
        Seat::mgr()->sendKeyboardKey(event.timeMs, event.keycode, state);
    }

    updateKeyboardsLeds(pKeyboard);
}

void CInputManager::onKeyboardMod(SP<IKeyboard> pKeyboard) {
    static auto PSENDMOD = CConfigValue<Config::INTEGER>("input-capture:capture_modifiers");
    if (!pKeyboard->m_enabled)
        return;

    const bool DISALLOWACTION = pKeyboard->isVirtual() && shouldIgnoreVirtualKeyboard(pKeyboard);

    const auto IME               = m_relay.m_inputMethod.lock();
    const bool HASIME            = IME && IME->hasGrab();
    const bool USEIME            = HASIME && !DISALLOWACTION;
    auto       MODS              = pKeyboard->m_modifiersState;
    const auto DEPRESSED_MODS_HL = xkbModsToHyprland(pKeyboard, MODS.depressed);

    if (*PSENDMOD) {
        PROTO::inputCapture->modifiers(MODS.depressed, MODS.latched, MODS.locked, MODS.group);

        if (PROTO::inputCapture->isCaptured()) {
            m_lastMods = shareModsFromAllKBs(DEPRESSED_MODS_HL);
            return;
        }
    }

    // use merged mods states when sending to ime or when sending to seat with no ime
    // if passing from ime, send mods directly without merging
    if (USEIME || !HASIME) {
        const auto ALLMODS = shareModsFromAllKBs(DEPRESSED_MODS_HL);
        MODS.depressed |= hyprlandModsToXkb(pKeyboard, ALLMODS);
        m_lastMods = ALLMODS;
    }

    if (USEIME) {
        IME->setKeyboard(pKeyboard);
        IME->sendMods(MODS.depressed, MODS.latched, MODS.locked, MODS.group);
    } else {
        Seat::mgr()->setKeyboard(pKeyboard);
        Seat::mgr()->sendKeyboardMods(MODS.depressed, MODS.latched, MODS.locked, MODS.group);
    }

    updateKeyboardsLeds(pKeyboard);

    if (pKeyboard->m_modifiersState.group != pKeyboard->m_activeLayout) {
        pKeyboard->m_activeLayout = pKeyboard->m_modifiersState.group;

        const auto LAYOUT = pKeyboard->getActiveLayout();

        LOG(Log::DEBUG, "LAYOUT CHANGED TO {} GROUP {}", LAYOUT, MODS.group);

        IPC::Socket2::sock()->postEvent({"activelayout", std::format("{},{}", pKeyboard->m_hlName, LAYOUT)});
        Event::bus()->m_events.input.keyboard.layout.emit(pKeyboard, LAYOUT);
    }
}

bool CInputManager::shouldIgnoreVirtualKeyboard(SP<IKeyboard> pKeyboard) {
    if (!pKeyboard)
        return true;

    if (!pKeyboard->isVirtual())
        return false;

    const auto CLIENT = pKeyboard->getClient();

    const auto DISALLOWACTION = CLIENT && !m_relay.m_inputMethod.expired() && m_relay.m_inputMethod->grabClient() == CLIENT;

    if (DISALLOWACTION)
        pKeyboard->setShareStatesAuto(false);

    return DISALLOWACTION;
}

void CInputManager::refocus(std::optional<PHLWINDOW> pwindow, std::optional<Vector2D> overridePos, const eReFocusFlags flag) {

    // forces refocus by default
    eMouseMoveFlags mouseMoveFlag = eMouseMoveFlags::MOUSE_MOVE_POINTER_REFOCUS_FORCE | eMouseMoveFlags::MOUSE_MOVE_KEYBOARD_REFOCUS_FORCE;

    if (flag & eReFocusFlags::REFOCUS_POINTER_FORCE_SOFT) {
        mouseMoveFlag &= ~eMouseMoveFlags::MOUSE_MOVE_POINTER_REFOCUS_FORCE;
        mouseMoveFlag |= eMouseMoveFlags::MOUSE_MOVE_POINTER_REFOCUS_FORCE_SOFT;
    } else if (flag & eReFocusFlags::REFOCUS_POINTER_BAN) {
        mouseMoveFlag &= ~eMouseMoveFlags::MOUSE_MOVE_POINTER_REFOCUS_FORCE;
        mouseMoveFlag |= eMouseMoveFlags::MOUSE_MOVE_POINTER_REFOCUS_BAN;
    }

    if (flag & eReFocusFlags::REFOCUS_KEYBOARD_FORCE_SOFT) {
        mouseMoveFlag &= ~eMouseMoveFlags::MOUSE_MOVE_KEYBOARD_REFOCUS_FORCE;
        mouseMoveFlag |= eMouseMoveFlags::MOUSE_MOVE_KEYBOARD_REFOCUS_FORCE_SOFT;
    } else if (flag & eReFocusFlags::REFOCUS_KEYBOARD_BAN) {
        mouseMoveFlag &= ~eMouseMoveFlags::MOUSE_MOVE_KEYBOARD_REFOCUS_FORCE;
        mouseMoveFlag |= eMouseMoveFlags::MOUSE_MOVE_KEYBOARD_REFOCUS_BAN;
    }

    const auto WINDOW = pwindow.value_or(nullptr);
    if (WINDOW)
        m_forcedFocus = WINDOW;

    mouseMoveUnified(0, mouseMoveFlag, overridePos);

    if (WINDOW)
        m_forcedFocus.reset();

    Seat::mgr()->sendPointerFrame();
}

void CInputManager::refocusPointer() {
    if (!anyHidHasCap(HID_INPUT_CAPABILITY_POINTER))
        return;

    mouseMoveUnified(Time::millis(Time::steadyNow()), eMouseMoveFlags::MOUSE_MOVE_POINTER_ONLY);
}

bool CInputManager::refocusLastWindow(PHLMONITOR pMonitor) {
    if (!m_exclusiveKeyboardLSes.empty()) {
        LOG(Log::DEBUG, "CInputManager::refocusLastWindow: ignoring, exclusive LS present.");
        return false;
    }

    auto constraintGuard = m_pointerConstraints.suspend();

    if (!pMonitor) {
        refocus();
        return true;
    }

    Vector2D               surfaceCoords;
    PHLLS                  pFoundLayerSurface;
    SP<CWLSurfaceResource> foundSurface = nullptr;

    Input::mgr()->releaseAllMouseButtons();

    // then any surfaces above windows on the same monitor
    if (!foundSurface) {
        foundSurface = Desktop::viewState()->hitTest().layerSurfaceAt(Input::mgr()->getMouseCoordsInternal(), &pMonitor->m_layerSurfaceLayers[ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY],
                                                                      &surfaceCoords, &pFoundLayerSurface);
        if (pFoundLayerSurface && pFoundLayerSurface->m_keyboardInteractivity == ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND)
            foundSurface = nullptr;
    }

    if (!foundSurface) {
        foundSurface = Desktop::viewState()->hitTest().layerSurfaceAt(Input::mgr()->getMouseCoordsInternal(), &pMonitor->m_layerSurfaceLayers[ZWLR_LAYER_SHELL_V1_LAYER_TOP],
                                                                      &surfaceCoords, &pFoundLayerSurface);
        if (pFoundLayerSurface && pFoundLayerSurface->m_keyboardInteractivity == ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND)
            foundSurface = nullptr;
    }

    if (!foundSurface && Desktop::focusState()->window() && Desktop::focusState()->window()->m_monitor == pMonitor && Desktop::focusState()->window()->m_workspace &&
        Desktop::focusState()->window()->m_workspace->isVisibleNotCovered()) {
        // then the last focused window if we're on the same workspace as it
        const auto PLASTWINDOW = Desktop::focusState()->window();
        Desktop::focusState()->fullWindowFocus(PLASTWINDOW, Desktop::FOCUS_REASON_FFM);
    } else {
        // otherwise fall back to a normal refocus.

        if (foundSurface && !foundSurface->m_hlSurface->keyboardFocusable()) {
            const auto PLASTWINDOW = Desktop::focusState()->window();
            Desktop::focusState()->fullWindowFocus(PLASTWINDOW, Desktop::FOCUS_REASON_FFM);
        }

        refocus();
    }

    return true;
}

void CInputManager::unconstrainMouse() {
    m_pointerConstraints.release();
}

bool CInputManager::isConstrained() {
    // Preserve the native-only focus-stealing policy. Rule confinement shares
    // motion enforcement and release, but does not prevent new windows focusing.
    return m_pointerConstraints.nativeActive();
}

bool CInputManager::isLocked() {
    return m_pointerConstraints.locked();
}

CPointerConstraintController& CInputManager::pointerConstraints() {
    return m_pointerConstraints;
}

CDeviceEventRouter& CInputManager::deviceEventRouter() {
    return m_deviceEventRouter;
}

bool CInputManager::hasHeldButtons() {
    return !m_currentlyHeldButtons.empty();
}

void CInputManager::updateCapabilities() {
    uint32_t caps = 0;

    for (auto const& h : m_hids) {
        if (h.expired())
            continue;

        caps |= h->getCapabilities();
    }

    Seat::mgr()->updateCapabilities(caps);
    m_capabilities = caps;
}

const std::vector<uint32_t>& CInputManager::getKeysFromAllKBs() {
    return m_pressed;
}

Input::ModifierMask CInputManager::getModsFromAllKBs() {
    return m_lastMods;
}

bool CInputManager::shareKeyFromAllKBs(uint32_t key, bool pressed) {
    bool finalState = pressed;

    if (finalState)
        return finalState;

    for (auto const& kb : m_keyboards) {
        if (!kb->shareStates())
            continue;

        if (kb->isVirtual() && shouldIgnoreVirtualKeyboard(kb))
            continue;

        if (!kb->m_enabled)
            continue;

        const bool PRESSED = kb->getPressed(key);
        if (PRESSED)
            return PRESSED;
    }

    return finalState;
}

Input::ModifierMask CInputManager::shareModsFromAllKBs(Input::ModifierMask mask) {
    Input::ModifierMask finalMask = mask;

    for (auto const& kb : m_keyboards) {
        if (!kb->shareStates())
            continue;

        if (kb->isVirtual() && shouldIgnoreVirtualKeyboard(kb))
            continue;

        if (!kb->m_enabled)
            continue;

        finalMask |= kb->getModifiers();
    }

    return finalMask;
}

void CInputManager::disableAllKeyboards(bool virt) {

    for (auto const& k : m_keyboards) {
        if (k->isVirtual() != virt)
            continue;

        k->m_active = false;
    }
}

void CInputManager::newTouchDevice(SP<Aquamarine::ITouch> pDevice) {
    const auto PNEWDEV = m_touches.emplace_back(CTouchDevice::create(pDevice));
    registerHID(PNEWDEV, PNEWDEV->m_deviceName);

    setTouchDeviceConfigs(PNEWDEV);
    m_deviceEventRouter.attachTouch(PNEWDEV);

    PNEWDEV->m_events.destroy.listenStatic([this, dev = PNEWDEV.get()] {
        auto PDEV = dev->m_self.lock();

        if (!PDEV)
            return;

        destroyTouchDevice(PDEV);
    });

    LOG(Log::DEBUG, "New touch device added at {:x}", rc<uintptr_t>(PNEWDEV.get()));
}

void CInputManager::setTouchDeviceConfigs(SP<ITouch> dev) {
    if (dev) {
        DeviceConfig::applyTouch(dev);
        return;
    }

    for (auto const& m : m_touches) {
        DeviceConfig::applyTouch(m);
    }
}

void CInputManager::setTabletConfigs() {
    for (auto const& t : m_tablets) {
        DeviceConfig::applyTablet(t);
    }
}

void CInputManager::setTabletToolConfigs() {
    for (auto const& t : m_tabletTools) {
        DeviceConfig::applyTabletTool(t);
    }
}

void CInputManager::newSwitch(SP<Aquamarine::ISwitch> pDevice) {
    const auto PNEWDEV = &m_switches.emplace_back();
    PNEWDEV->pDevice   = pDevice;

    LOG(Log::DEBUG, "New switch with name \"{}\" added", pDevice->getName());

    PNEWDEV->listeners.destroy = pDevice->events.destroy.listen([this, PNEWDEV] { destroySwitch(PNEWDEV); });

    PNEWDEV->listeners.fire = pDevice->events.fire.listen([PNEWDEV](const Aquamarine::ISwitch::SFireEvent& event) {
        const auto NAME = PNEWDEV->pDevice->getName();

        LOG(Log::DEBUG, "Switch {} fired, triggering binds.", NAME);

        Keybinds::mgr()->onSwitchEvent(NAME);

        if (event.enable) {
            LOG(Log::DEBUG, "Switch {} turn on, triggering binds.", NAME);
            Keybinds::mgr()->onSwitchOnEvent(NAME);
        } else {
            LOG(Log::DEBUG, "Switch {} turn off, triggering binds.", NAME);
            Keybinds::mgr()->onSwitchOffEvent(NAME);
        }
    });
}

void CInputManager::destroySwitch(SSwitchDevice* pDevice) {
    m_switches.remove(*pDevice);
}

void CInputManager::registerHID(SP<IHID> hid, const std::string& name) {
    m_hids.emplace_back(hid);

    try {
        hid->m_hlName = getNameForNewDevice(name);
    } catch (std::exception& e) {
        LOG(Log::ERR, "Device {} had no name??? {}", name, e.what()); // logic error
    }
}

std::string CInputManager::getNameForNewDevice(std::string internalName) {

    auto proposedNewName = deviceNameToInternalString(internalName);
    int  dupeno          = 0;

    auto makeNewName = [&]() {
        return std::format("{}{}", proposedNewName.empty() ? "unknown-device" : proposedNewName, dupeno == 0 ? std::string{} : std::format("-{}", dupeno));
    };

    while (std::ranges::find_if(m_hids, [&](const auto& other) { return other->m_hlName == makeNewName(); }) != m_hids.end())
        dupeno++;

    return makeNewName();
}

void CInputManager::releaseAllMouseButtons() {
    const auto buttonsCopy = m_currentlyHeldButtons;

    if (PROTO::data->dndActive())
        return;

    for (auto const& mb : buttonsCopy) {
        Seat::mgr()->sendPointerButton(Time::millis(Time::steadyNow()), mb.button, WL_POINTER_BUTTON_STATE_RELEASED);
    }

    m_currentlyHeldButtons.clear();
    m_swallowedFocusButtons.clear();
}

void CInputManager::setCursorIconOnBorder(PHLWINDOW w) {
    // ignore X11 OR windows, they shouldn't be touched
    if (w->backend().isX11() && w->backend().traits().overrideRedirect) {
        Pointer::Cursor::overrideController()->unsetOverride(Pointer::Cursor::CURSOR_OVERRIDE_WINDOW_EDGE);
        return;
    }

    static auto          PEXTENDBORDERGRAB = CConfigValue<Config::INTEGER>("general:extend_border_grab_area");
    const int            BORDERSIZE        = w->presentation().borderSize();
    const auto           ROUNDING          = w->presentation().rounding();

    const auto           mouseCoords      = getMouseCoordsInternal();
    CBox                 box              = w->getWindowMainSurfaceBox();
    eBorderIconDirection direction        = BORDERICON_NONE;
    CBox                 boxFullGrabInput = {box.x - *PEXTENDBORDERGRAB - BORDERSIZE, box.y - *PEXTENDBORDERGRAB - BORDERSIZE, box.width + 2 * (*PEXTENDBORDERGRAB + BORDERSIZE),
                                             box.height + 2 * (*PEXTENDBORDERGRAB + BORDERSIZE)};

    if (w->hasPopupAt(mouseCoords))
        direction = BORDERICON_NONE;
    else if (!boxFullGrabInput.containsPoint(mouseCoords) || (!m_currentlyHeldButtons.empty() && !Layout::mgr()->dragController()->target()))
        direction = BORDERICON_NONE;
    else {

        bool onDeco = false;

        for (auto const& wd : w->presentation().decorations()) {
            if (!(wd->getDecorationFlags() & DECORATION_ALLOWS_MOUSE_INPUT))
                continue;

            if (Render::decorationPositioner()->getWindowDecorationBox(wd.get()).containsPoint(mouseCoords)) {
                onDeco = true;
                break;
            }
        }

        if (onDeco)
            direction = BORDERICON_NONE;
        else if (!box.containsPoint(mouseCoords) || w->presentation().isInCurvedCorner(mouseCoords.x, mouseCoords.y))
            direction = Input::borderIconDirection(mouseCoords - box.pos(), box.size(), ROUNDING, BORDERSIZE);
    }

    if (direction == m_borderIconDirection)
        return;

    m_borderIconDirection = direction;

    switch (direction) {
        case BORDERICON_NONE: Pointer::Cursor::overrideController()->unsetOverride(Pointer::Cursor::CURSOR_OVERRIDE_WINDOW_EDGE); break;
        case BORDERICON_UP: Pointer::Cursor::overrideController()->setOverride("top_side", Pointer::Cursor::CURSOR_OVERRIDE_WINDOW_EDGE); break;
        case BORDERICON_DOWN: Pointer::Cursor::overrideController()->setOverride("bottom_side", Pointer::Cursor::CURSOR_OVERRIDE_WINDOW_EDGE); break;
        case BORDERICON_LEFT: Pointer::Cursor::overrideController()->setOverride("left_side", Pointer::Cursor::CURSOR_OVERRIDE_WINDOW_EDGE); break;
        case BORDERICON_RIGHT: Pointer::Cursor::overrideController()->setOverride("right_side", Pointer::Cursor::CURSOR_OVERRIDE_WINDOW_EDGE); break;
        case BORDERICON_UP_LEFT: Pointer::Cursor::overrideController()->setOverride("top_left_corner", Pointer::Cursor::CURSOR_OVERRIDE_WINDOW_EDGE); break;
        case BORDERICON_DOWN_LEFT: Pointer::Cursor::overrideController()->setOverride("bottom_left_corner", Pointer::Cursor::CURSOR_OVERRIDE_WINDOW_EDGE); break;
        case BORDERICON_UP_RIGHT: Pointer::Cursor::overrideController()->setOverride("top_right_corner", Pointer::Cursor::CURSOR_OVERRIDE_WINDOW_EDGE); break;
        case BORDERICON_DOWN_RIGHT: Pointer::Cursor::overrideController()->setOverride("bottom_right_corner", Pointer::Cursor::CURSOR_OVERRIDE_WINDOW_EDGE); break;
    }
}

void CInputManager::clearBorderIcon() {
    if (m_borderIconDirection == BORDERICON_NONE)
        return;

    m_borderIconDirection = BORDERICON_NONE;
    Pointer::Cursor::overrideController()->unsetOverride(Pointer::Cursor::CURSOR_OVERRIDE_WINDOW_EDGE);
}

void CInputManager::recheckMouseWarpOnMouseInput() {
    static auto PWARPFORNONMOUSE = CConfigValue<Config::BOOL>("cursor:warp_back_after_non_mouse_input");

    if (!m_lastInputMouse && *PWARPFORNONMOUSE)
        Pointer::mgr()->warpTo(m_lastMousePos);
}

void CInputManager::onSwipeBegin(IPointer::SSwipeBeginEvent e) {
    Event::SCallbackInfo info;
    Event::bus()->m_events.gesture.swipe.begin.emit(e, info);
    if (info.cancelled)
        return;

    Input::Trackpad::gestures()->gestureBegin(e);

    PROTO::pointerGestures->swipeBegin(e.timeMs, e.fingers);
}

void CInputManager::onSwipeUpdate(IPointer::SSwipeUpdateEvent e) {
    Event::SCallbackInfo info;
    Event::bus()->m_events.gesture.swipe.update.emit(e, info);
    if (info.cancelled)
        return;

    Input::Trackpad::gestures()->gestureUpdate(e);

    PROTO::pointerGestures->swipeUpdate(e.timeMs, e.delta);
}

void CInputManager::onSwipeEnd(IPointer::SSwipeEndEvent e) {
    Event::SCallbackInfo info;
    Event::bus()->m_events.gesture.swipe.end.emit(e, info);
    if (info.cancelled)
        return;

    Input::Trackpad::gestures()->gestureEnd(e);

    PROTO::pointerGestures->swipeEnd(e.timeMs, e.cancelled);
}

void CInputManager::onPinchBegin(IPointer::SPinchBeginEvent e) {
    Event::SCallbackInfo info;
    Event::bus()->m_events.gesture.pinch.begin.emit(e, info);
    if (info.cancelled)
        return;

    Input::Trackpad::gestures()->gestureBegin(e);

    PROTO::pointerGestures->pinchBegin(e.timeMs, e.fingers);
}

void CInputManager::onPinchUpdate(IPointer::SPinchUpdateEvent e) {
    Event::SCallbackInfo info;
    Event::bus()->m_events.gesture.pinch.update.emit(e, info);
    if (info.cancelled)
        return;

    Input::Trackpad::gestures()->gestureUpdate(e);

    PROTO::pointerGestures->pinchUpdate(e.timeMs, e.delta, e.scale, e.rotation);
}

void CInputManager::onPinchEnd(IPointer::SPinchEndEvent e) {
    Event::SCallbackInfo info;
    Event::bus()->m_events.gesture.pinch.end.emit(e, info);
    if (info.cancelled)
        return;

    Input::Trackpad::gestures()->gestureEnd(e);

    PROTO::pointerGestures->pinchEnd(e.timeMs, e.cancelled);
}
