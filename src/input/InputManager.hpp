#pragma once

#include "../defines.hpp"
#include <list>
#include <any>
#include "../helpers/WLClasses.hpp"
#include "../helpers/time/Timer.hpp"
#include "InputMethodRelay.hpp"
#include "PointerConstraintController.hpp"
#include "BorderIconDirection.hpp"
#include "../helpers/signal/Signal.hpp"
#include "../desktop/view/WLSurface.hpp"
#include "../devices/IPointer.hpp"
#include "../devices/ITouch.hpp"
#include "../devices/IKeyboard.hpp"
#include "../devices/Tablet.hpp"
#include "../sessionLock/SessionLockManager.hpp"
#include "../seat/SeatManager.hpp"
#include "../helpers/memory/ManagerRegistry.hpp"

namespace NProtocols {
    class CProtocolManager;
}
namespace Seat {
    class CSeatManager;
}
namespace Pointer::Cursor {
    class CShapeOverrideController;
}
namespace Event {
    class CEventBus;
}

class CPointerConstraint;
class CIdleInhibitor;
class CVirtualKeyboardV1Resource;
class CVirtualPointerV1Resource;
class IKeyboard;

AQUAMARINE_FORWARD(IPointer);
AQUAMARINE_FORWARD(IKeyboard);
AQUAMARINE_FORWARD(ITouch);
AQUAMARINE_FORWARD(ISwitch);
AQUAMARINE_FORWARD(ITablet);
AQUAMARINE_FORWARD(ITabletTool);
AQUAMARINE_FORWARD(ITabletPad);

enum eClickBehaviorMode : uint8_t {
    CLICKMODE_DEFAULT = 0,
    CLICKMODE_KILL
};

enum eMouseBindMode : int8_t {
    MBIND_INVALID            = -1,
    MBIND_MOVE               = 0,
    MBIND_RESIZE             = 1,
    MBIND_RESIZE_BLOCK_RATIO = 2,
    MBIND_RESIZE_FORCE_RATIO = 3
};

struct STouchData {
    struct SConsumedTouch {
        WP<ITouch> device;
        int32_t    id = 0;
    };

    struct SWorkspaceSwipe {
        WP<ITouch>          device;
        int32_t             id        = 0;
        uint64_t            sessionID = 0;
        PHLMONITORREF       monitor;
        bool                fromEnd = false;
        CHyprSignalListener deviceDestroy;
    };

    std::optional<SWorkspaceSwipe>       workspaceSwipe;
    std::vector<SConsumedTouch>          consumedTouches;

    WP<SessionLock::SSessionLockSurface> touchFocusLockSurface;
    PHLWINDOWREF                         touchFocusWindow;
    PHLLSREF                             touchFocusLS;
    WP<CWLSurfaceResource>               touchFocusSurface;
    Vector2D                             touchSurfaceOrigin;
    Vector2D                             lastTouchPos;
};

// The third row is always 0 0 1 and is not expected by `libinput_device_config_calibration_set_matrix`
static const float MATRICES[8][6] = {{// normal
                                      1, 0, 0, 0, 1, 0},
                                     {// rotation 90°
                                      0, -1, 1, 1, 0, 0},
                                     {// rotation 180°
                                      -1, 0, 1, 0, -1, 1},
                                     {// rotation 270°
                                      0, 1, 0, -1, 0, 1},
                                     {// flipped
                                      -1, 0, 1, 0, 1, 0},
                                     {// flipped + rotation 90°
                                      0, 1, 0, 1, 0, 0},
                                     {// flipped + rotation 180°
                                      1, 0, 0, 0, -1, 1},
                                     {// flipped + rotation 270°
                                      0, -1, 1, -1, 0, 1}};

class CWorkspaceSwipeGesture;

namespace Input {

    enum class eMouseMoveFlags : uint16_t {
        MOUSE_MOVE_NONE = 0,
        // force allowing of pointer/kb refocus when it otherwise would not be allowed
        MOUSE_MOVE_POINTER_REFOCUS_FORCE  = 1 << 0,
        MOUSE_MOVE_KEYBOARD_REFOCUS_FORCE = 1 << 1,
        // soft only bypasses some checks while hard bypasses all
        MOUSE_MOVE_POINTER_REFOCUS_FORCE_SOFT  = 1 << 2,
        MOUSE_MOVE_KEYBOARD_REFOCUS_FORCE_SOFT = 1 << 3,

        MOUSE_MOVE_POINTER_REFOCUS_BAN  = 1 << 4,
        MOUSE_MOVE_KEYBOARD_REFOCUS_BAN = 1 << 5,
        // mouse moved as a result of physical mouse input
        MOUSE_MOVE_MOUSE_INPUT = 1 << 6,
        // only move the pointer (not a full mouse move)
        MOUSE_MOVE_POINTER_ONLY = 1 << 7,
        MOUSE_MOVE_SIMULATED    = 1 << 8,
    };
    EXPOSE_ENUM_AS_MASK_PLAIN(eMouseMoveFlags)

    enum class eReFocusFlags : uint8_t {
        REFOCUS_FORCE_NONE = 0,

        REFOCUS_POINTER_FORCE  = 1 << 0,
        REFOCUS_KEYBOARD_FORCE = 1 << 1,

        REFOCUS_POINTER_FORCE_SOFT  = 1 << 2,
        REFOCUS_KEYBOARD_FORCE_SOFT = 1 << 3,

        REFOCUS_POINTER_BAN  = 1 << 4,
        REFOCUS_KEYBOARD_BAN = 1 << 5,
    };
    EXPOSE_ENUM_AS_MASK_PLAIN(eReFocusFlags)

    class CInputManager : public Core::Manager<NProtocols::CProtocolManager, Seat::CSeatManager, Pointer::Cursor::CShapeOverrideController, Event::CEventBus> {
      public:
        CInputManager();
        ~CInputManager();

        void               onMouseMoved(IPointer::SMotionEvent);
        void               onMouseWarp(IPointer::SMotionAbsoluteEvent);
        void               onMouseButton(IPointer::SButtonEvent, SP<IPointer>);
        void               onMouseWheel(IPointer::SAxisEvent, SP<IPointer> pointer = nullptr);
        void               onPointerFrame();
        void               onKeyboardKey(const IKeyboard::SKeyEvent&, SP<IKeyboard>);
        void               onMouseFrame();
        void               onKeyboardMod(SP<IKeyboard>);

        void               newKeyboard(SP<IKeyboard>);
        void               newKeyboard(SP<Aquamarine::IKeyboard>);
        void               newVirtualKeyboard(SP<CVirtualKeyboardV1Resource>);
        void               newMouse(SP<IPointer>);
        void               newMouse(SP<Aquamarine::IPointer>);
        void               newVirtualMouse(SP<CVirtualPointerV1Resource>);
        void               newTouchDevice(SP<Aquamarine::ITouch>);
        void               newSwitch(SP<Aquamarine::ISwitch>);
        void               newTabletPad(SP<Aquamarine::ITabletPad>);
        void               newTablet(SP<Aquamarine::ITablet>);
        void               destroyTouchDevice(SP<ITouch>);
        void               destroyKeyboard(SP<IKeyboard>);
        void               destroyPointer(SP<IPointer>);
        void               destroyTablet(SP<CTablet>);
        void               destroyTabletTool(SP<CTabletTool>);
        void               destroyTabletPad(SP<CTabletPad>);
        void               destroySwitch(SSwitchDevice*);

        void               unconstrainMouse();
        bool               isConstrained();
        bool               isLocked();
        bool               hasHeldButtons();

        bool               anyHidHasCap(eHIDCapabilityType type);

        Vector2D           getMouseCoordsInternal();
        void               refocus(std::optional<Vector2D> overridePos = std::nullopt, const eReFocusFlags flag = eReFocusFlags::REFOCUS_FORCE_NONE);
        void               refocusPointer();
        bool               refocusLastWindow(PHLMONITOR pMonitor);
        void               simulateMouseMovement();
        void               sendMotionEventsToFocused();

        void               setKeyboardLayout();
        void               setPointerConfigs();
        void               setTouchDeviceConfigs(SP<ITouch> dev = nullptr);
        void               setTabletConfigs();
        void               setTabletToolConfigs();

        void               updateCapabilities();
        void               updateKeyboardsLeds(SP<IKeyboard>);

        void               setClickMode(eClickBehaviorMode);
        eClickBehaviorMode getClickMode();
        void               processMouseRequest(const Seat::CSeatManager::SSetCursorEvent& event);

        void               onTouchDown(ITouch::SDownEvent);
        void               onTouchUp(ITouch::SUpEvent, SP<ITouch> device);
        void               onTouchMove(ITouch::SMotionEvent, SP<ITouch> device);
        void               onTouchCancel(ITouch::SCancelEvent, SP<ITouch> device);

        void               onSwipeBegin(IPointer::SSwipeBeginEvent);
        void               onSwipeEnd(IPointer::SSwipeEndEvent);
        void               onSwipeUpdate(IPointer::SSwipeUpdateEvent);

        void               onPinchBegin(IPointer::SPinchBeginEvent);
        void               onPinchUpdate(IPointer::SPinchUpdateEvent);
        void               onPinchEnd(IPointer::SPinchEndEvent);

        void               onTabletAxis(CTablet::SAxisEvent);
        void               onTabletProximity(CTablet::SProximityEvent);
        void               onTabletTip(CTablet::STipEvent);
        void               onTabletButton(CTablet::SButtonEvent);

        STouchData         m_touchData;

        // for refocus to be forced
        PHLWINDOWREF                 m_forcedFocus;

        std::vector<SP<IKeyboard>>   m_keyboards;
        std::vector<SP<IPointer>>    m_pointers;
        std::vector<SP<ITouch>>      m_touches;
        std::vector<SP<CTablet>>     m_tablets;
        std::vector<SP<CTabletTool>> m_tabletTools;
        std::vector<SP<CTabletPad>>  m_tabletPads;
        std::vector<WP<IHID>>        m_hids; // general container for all HID devices connected to the input manager.

        // Switches
        std::list<SSwitchDevice> m_switches;

        // Exclusive layer surfaces
        std::vector<PHLLSREF> m_exclusiveKeyboardLSes;

        // constraints
        CPointerConstraintController&       pointerConstraints();
        std::vector<WP<CPointerConstraint>> m_constraints;

        //
        void              newIdleInhibitor(std::any);
        void              recheckIdleInhibitorStatus();
        bool              isWindowInhibiting(const PHLWINDOW& pWindow, bool onlyHl = true);

        CTimer            m_lastCursorMovement;

        CInputMethodRelay m_relay;

        // for shared mods
        const std::vector<uint32_t>& getKeysFromAllKBs();
        Input::ModifierMask          getModsFromAllKBs();
        Input::ModifierMask          xkbModsToHyprland(SP<IKeyboard> relative, uint32_t mask);
        uint32_t                     hyprlandModsToXkb(SP<IKeyboard> relative, Input::ModifierMask mask);

        // for virtual keyboards: whether we should respect them as normal ones
        bool        shouldIgnoreVirtualKeyboard(SP<IKeyboard>);

        std::string getNameForNewDevice(std::string);

        void        releaseAllMouseButtons();

        bool        m_lastPointerHitOnLS = false;

        // for hard input e.g. clicks
        bool m_hardInput = false;

        // for hiding cursor on touch
        bool m_lastInputTouch = false;

        // for hiding cursor on tablet
        bool m_lastInputTablet = false;

        // for tracking mouse refocus
        PHLWINDOWREF m_mouseFocusCandidate;
        PHLWINDOWREF m_lastMouseFocus;

        //
        bool m_emptyFocusCursorSet = false;

      private:
        CPointerConstraintController m_pointerConstraints;

        // Listeners
        struct {
            CHyprSignalListener setCursorShape;
            CHyprSignalListener newIdleInhibitor;
            CHyprSignalListener newVirtualKeyboard;
            CHyprSignalListener newVirtualMouse;
            CHyprSignalListener setCursor;
            CHyprSignalListener overrideChanged;
        } m_listeners;

        bool                 m_cursorImageOverridden = false;
        eBorderIconDirection m_borderIconDirection   = BORDERICON_NONE;

        // for click behavior override
        eClickBehaviorMode m_clickBehavior        = CLICKMODE_DEFAULT;
        Vector2D           m_lastCursorPosFloored = Vector2D();

        void               setupKeyboard(SP<IKeyboard> keeb);
        void               setupMouse(SP<IPointer> mauz);

        void               processMouseDownNormal(const IPointer::SButtonEvent& e, SP<IPointer>);
        void               processMouseDownKill(const IPointer::SButtonEvent& e);

        bool               cursorImageUnlocked();

        void               disableAllKeyboards(bool virt = false);

        uint32_t           m_capabilities = 0;

        void mouseMoveUnified(const uint32_t time, const eMouseMoveFlags flag = eMouseMoveFlags::MOUSE_MOVE_NONE, const std::optional<Vector2D> overridePos = std::nullopt);
        void recheckMouseWarpOnMouseInput();

        SP<CTabletTool> ensureTabletToolPresent(SP<Aquamarine::ITabletTool>);

        void            applyConfigToKeyboard(SP<IKeyboard>);

        // this will be set after a refocus()
        WP<CWLSurfaceResource> m_foundSurfaceToFocus;
        PHLLSREF               m_foundLsToFocus;
        PHLWINDOWREF           m_foundWindowToFocus;

        // used for warping back after non-mouse input
        Vector2D m_lastMousePos   = {};
        double   m_mousePosDelta  = 0;
        bool     m_lastInputMouse = true;

        // for holding focus on buttons held
        bool m_focusHeldByButtons   = false;
        bool m_refocusHeldByButtons = false;

        struct SHeldPointerButton {
            uint32_t     button = 0;
            WP<IPointer> pointer;
        };

        // for releasing mouse buttons
        std::list<SHeldPointerButton> m_currentlyHeldButtons;

        // for swallowing button presses that triggered a focus change
        std::vector<SHeldPointerButton> m_swallowedFocusButtons;

        // idle inhibitors
        struct SIdleInhibitor {
            SP<CIdleInhibitor>  inhibitor;
            bool                nonDesktop = false;
            CHyprSignalListener resourceDestroyListener;
            CHyprSignalListener surfaceDestroyListener;
        };
        std::vector<UP<SIdleInhibitor>> m_idleInhibitors;

        void                            setBorderCursorIcon(eBorderIconDirection);
        void                            setCursorIconOnBorder(PHLWINDOW w);

        // cursor surface
        struct {
            bool                          hidden = false; // null surface = hidden
            SP<Desktop::View::CWLSurface> wlSurface;
            Vector2D                      vHotspot;
            std::string                   name; // if not empty, means set by name.
        } m_cursorSurfaceInfo;

        void restoreCursorIcon();
        void restoreCursorIconFor(PHLWINDOW window, const Vector2D& coords);
        void restoreCursorIconToApp(); // no-op if restored

        // discrete scrolling emulation using v120 data
        struct {
            bool     lastEventSign     = false;
            bool     lastEventAxis     = false;
            uint32_t lastEventTime     = 0;
            uint32_t accumulatedScroll = 0;
        } m_scrollWheelState;
        bool                  m_pointerAxisFramePending = false;

        bool                  shareKeyFromAllKBs(uint32_t key, bool pressed);
        Input::ModifierMask   shareModsFromAllKBs(Input::ModifierMask mask);
        std::vector<uint32_t> m_pressed;
        Input::ModifierMask   m_lastMods = Input::HL_MODIFIER_NONE;

        friend class Desktop::View::CWLSurface;
        friend class ::CWorkspaceSwipeGesture;
    };

    UP<CInputManager>& mgr();
}
