#pragma once

#include "../desktop/DesktopTypes.hpp"
#include "../helpers/signal/Signal.hpp"

#include <cstdint>
#include <expected>
#include <string>
#include <variant>
#include <vector>

namespace Event {
    // an event registered at runtime, e.g. by a plugin
    class CCustomEvent {
      public:
        // maps a name to a ValidVariant
        // must have the same order as ValidVariant
        enum eType : uint8_t {
            TYPE_BOOL          = 0,
            TYPE_INT           = 1,
            TYPE_DOUBLE        = 2,
            TYPE_STRING        = 3,
            TYPE_WINDOW        = 4,
            TYPE_WORKSPACE     = 5,
            TYPE_LAYER_SURFACE = 6,
            TYPE_MONITOR       = 7,
        };

        using ValidVariant = std::variant<bool, int, double, std::string, PHLWINDOWREF, PHLWORKSPACEREF, PHLLSREF, PHLMONITORREF>;

        CCustomEvent(std::string name, std::vector<eType> argTypes);
        ~CCustomEvent();

        std::expected<void, std::string>           emit(const std::vector<ValidVariant>& args);

        std::string                                m_name;
        std::vector<eType>                         m_argTypes;
        CSignalT<const std::vector<ValidVariant>&> m_event;
    };
}
