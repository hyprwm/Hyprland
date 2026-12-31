#pragma once

#include "../../helpers/memory/Memory.hpp"
#include "../../helpers/signal/Signal.hpp"

#include <array>
#include <string>
#include "../../helpers/memory/ManagerRegistry.hpp"

namespace Pointer::Cursor {
    enum eCursorShapeOverrideGroup : uint8_t {
        // unknown group - lowest priority
        CURSOR_OVERRIDE_UNKNOWN = 0,
        // widgets in toolkit decorations
        CURSOR_OVERRIDE_DECORATION,
        // window edges for resizing from edge
        CURSOR_OVERRIDE_WINDOW_EDGE,
        // Drag and drop
        CURSOR_OVERRIDE_DND,
        // special action: Interactive::CDrag, kill, etc.
        CURSOR_OVERRIDE_SPECIAL_ACTION,

        //
        CURSOR_OVERRIDE_END,
    };

    class CShapeOverrideController : public Core::Manager<> {
      public:
        CShapeOverrideController()  = default;
        ~CShapeOverrideController() = default;

        CShapeOverrideController(const CShapeOverrideController&) = delete;
        CShapeOverrideController(CShapeOverrideController&)       = delete;
        CShapeOverrideController(CShapeOverrideController&&)      = delete;

        void setOverride(const std::string& name, eCursorShapeOverrideGroup group);
        void unsetOverride(eCursorShapeOverrideGroup group);

        struct {
            // if string is empty, override was cleared
            CSignalT<const std::string&> overrideChanged;
        } m_events;

      private:
        void                                         recheckOverridesResendIfChanged();

        std::array<std::string, CURSOR_OVERRIDE_END> m_overrides;
        std::string                                  m_overrideShape;
    };

    UP<CShapeOverrideController>& overrideController();
};