#pragma once

#include "../helpers/memory/Memory.hpp"
#include "../helpers/signal/Signal.hpp"
#include "../helpers/math/Math.hpp"
#include "../helpers/time/Time.hpp"

#include "../devices/DeviceEvents.hpp"
#include "../desktop/DesktopTypes.hpp"

#include "../SharedDefs.hpp"
#include <expected>
#include <unordered_map>
#include <variant>
#include <functional>
#include <optional>
#include "../helpers/memory/ManagerRegistry.hpp"
#include "CustomEvent.hpp"

class IKeyboard;
class CWLSurfaceResource;

namespace Render {
    class CRenderContext;
}

namespace Desktop {
    enum eFocusReason : uint32_t;
}

namespace Fullscreen {
    enum eFullscreenMode : int8_t;
}

namespace Desktop::View {
    struct SWindowStateUpdate;
}

namespace Event {
    struct SRenderStageEvent {
        eRenderStage stage = RENDER_PRE;
        PHLMONITOR   monitor;
        // Borrowed only for this synchronous emission; PRE and POST have no live context.
        std::optional<std::reference_wrapper<Render::CRenderContext>> context;
    };

    struct SCallbackInfo {
        bool cancelled = false; /* on cancellable events, will cancel the event. */
    };

    struct SViewDestroyEvent {
        PHLVIEWREF               view;
        Desktop::View::eViewType type = Desktop::View::VIEW_TYPE_WINDOW;
    };

    class CEventBus : public Core::Manager<> {
      public:
        CEventBus()  = default;
        ~CEventBus() = default;

        template <typename... Args>
        using Event = CSignalT<Args...>;

        template <typename... Args>
        using Cancellable = CSignalT<Args..., SCallbackInfo&>;

        struct {
            Event<> ready;
            Event<> tick;
            Event<> start;
            Event<> exit;

            struct {
                Event<PHLWINDOW>                                           create;
                Event<PHLWINDOW>                                           open;
                Event<PHLWINDOW>                                           openEarly;
                Event<PHLWINDOW>                                           openLate;
                Event<PHLWINDOWREF>                                        destroy;
                Event<PHLWINDOW>                                           close;
                Event<PHLWINDOW>                                           kill;
                Event<PHLWINDOW, Desktop::eFocusReason>                    active;
                Event<PHLWINDOW>                                           urgent;
                Event<PHLWINDOW>                                           title;
                Event<PHLWINDOW>                                           class_;
                Event<PHLWINDOW>                                           pin;
                Event<PHLWINDOW, Fullscreen::eFullscreenMode>              fullscreen;
                Event<PHLWINDOW, bool>                                     minimize;
                Event<PHLWINDOW, bool /* floating */>                      floating;
                Event<PHLWINDOW, const Desktop::View::SWindowStateUpdate&> updateState;
                Event<PHLWINDOW>                                           updateRules;
                Event<PHLWINDOW, PHLWORKSPACE>                             moveToWorkspace;
                Cancellable<PHLWINDOW>                                     bell;
            } window;

            struct {
                // the group's head window, whether the group was created or destroyed
                Event<PHLWINDOW, bool> toggled;
            } group;

            struct {
                // window, decoration name, position local to the decoration
                Event<PHLWINDOW, std::string, Vector2D> pointerMove;
                // window, decoration name, button, pressed, position local to the decoration
                Event<PHLWINDOW, std::string, uint32_t, bool, Vector2D> pointerButton;
            } decoration;

            struct {
                Event<PHLLS> opened;
                Event<PHLLS> closed;
                Event<PHLLS> updateRules;
            } layer;

            struct {
                Event<PHLVIEW>           create;
                Event<SViewDestroyEvent> destroy;
            } view;

            struct {
                struct {
                    Cancellable<Vector2D>                   move;
                    Cancellable<Input::SPointerButtonEvent> button;
                    Cancellable<Input::SPointerAxisEvent>   axis;
                } mouse;

                struct {
                    Cancellable<Input::SKeyEvent>            key;
                    Event<SP<IKeyboard>, const std::string&> layout;
                    Event<SP<CWLSurfaceResource>>            focus;
                } keyboard;

                struct {
                    Cancellable<Input::STabletAxisEvent>      axis;
                    Cancellable<Input::STabletButtonEvent>    button;
                    Cancellable<Input::STabletProximityEvent> proximity;
                    Cancellable<Input::STabletTipEvent>       tip;
                } tablet;

                struct {
                    Cancellable<Input::STouchCancelEvent> cancel;
                    Cancellable<Input::STouchDownEvent>   down;
                    Cancellable<Input::STouchUpEvent>     up;
                    Cancellable<Input::STouchMotionEvent> motion;
                } touch;
            } input;

            struct {
                Event<PHLMONITOR>        preChecks;
                Event<PHLMONITOR>        pre;
                Event<SRenderStageEvent> stage;
            } render;

            struct {
                Event<bool /* state start/stop */, uint8_t /* eScreenshareType */, const std::string& /* name */> state;
            } screenshare;

            struct {
                struct {
                    Cancellable<Input::SSwipeBeginEvent>  begin;
                    Cancellable<Input::SSwipeEndEvent>    end;
                    Cancellable<Input::SSwipeUpdateEvent> update;
                } swipe;

                struct {
                    Cancellable<Input::SPinchBeginEvent>  begin;
                    Cancellable<Input::SPinchEndEvent>    end;
                    Cancellable<Input::SPinchUpdateEvent> update;
                } pinch;
            } gesture;

            struct {
                Event<PHLMONITOR>                         newMon;     // new monitor
                Event<PHLMONITOR>                         destroyMon; // monitor hard removed

                Event<PHLMONITOR>                         preAdded;
                Event<PHLMONITOR>                         added; // connected (enabled)
                Event<PHLMONITOR>                         preRemoved;
                Event<PHLMONITOR>                         removed; // disconnected (disabled)
                Event<PHLMONITOR>                         preCommit;
                Event<PHLMONITOR>                         focused;
                Event<PHLMONITOR>                         cursorMoved;           // the cursor moved while on the monitor
                Event<PHLMONITOR>                         hardwareCursorChanged; // the monitor's hardware cursor plane moved or got a new image
                Event<PHLMONITOR>                         imageDescriptionChanged;
                Event<PHLMONITOR, const Time::steady_tp&> presented;

                Event<>                                   layoutChanged;
            } monitor;

            struct {
                Event<PHLWORKSPACE, PHLMONITOR> moveToMonitor;
                Event<PHLWORKSPACE>             active;
                Event<PHLWORKSPACE, PHLMONITOR> specialActive;
                Event<PHLWORKSPACEREF>          createdEarly;
                Event<PHLWORKSPACEREF>          createdLate;
                Event<PHLWORKSPACEREF>          removed;
                Event<PHLWORKSPACEREF>          renamed;
                Event<PHLWORKSPACE, uint32_t>   idChanged; // with the old numbered id
            } workspace;

            struct {
                Event<>           preReload;
                Event<>           reloaded;
                Event<const bool> props_refreshed;
            } config;

            struct {
                Event<const std::string&> submap;
            } keybinds;

            Event<SP<CCustomEvent>>                           pluginEventAdded;
            Event<std::string>                                pluginEventRemoved;
            std::unordered_map<std::string, SP<CCustomEvent>> plugin;

        } m_events;

        std::expected<void, std::string> addPluginEvent(SP<CCustomEvent> event);
        std::expected<void, std::string> removePluginEvent(const std::string& name);
    };

    UP<CEventBus>& bus();
};
