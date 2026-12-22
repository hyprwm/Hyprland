#pragma once

#include <optional>

#include "../../DesktopTypes.hpp"
#include "../../types/FullscreenTypes.hpp"
#include "../../../helpers/math/Math.hpp"

namespace Render {
    class IFramebuffer;
}

namespace Desktop::View {
    // What unmapping a window needs to remember along the way, shared between the unmap steps.
    struct SWindowUnmapContext {
        std::optional<Vector2D>     pendingSize;

        bool                        wasFullscreen           = false;
        Fullscreen::SFullscreenMode fullscreenModes         = {};
        bool                        fullscreenLayoutHandled = false;
        bool                        wasFocused              = false;

        PHLMONITOR                  monitor;
        PHLWINDOW                   restoredSwallowWindow;
        PHLWINDOW                   nextInGroup;

        SP<Render::IFramebuffer>    monitorSnapshot;
        SP<Render::IFramebuffer>    workspaceSnapshot;
    };
}
