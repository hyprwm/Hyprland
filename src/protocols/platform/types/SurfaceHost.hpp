#pragma once

#include <optional>
#include <string>

#include "../../../helpers/memory/Memory.hpp"
#include "../../../helpers/math/Math.hpp"

class CWLOutputProtocol;

struct SSurfaceHostVisibility {
    bool shown            = false;
    bool rendersUnfocused = false;
};

// What surface protocols need to know from whatever presents a surface. Implemented on the desktop side.
class ISurfaceHost {
  public:
    virtual ~ISurfaceHost() = default;

    // the surface's box in global logical coordinates
    virtual std::optional<CBox> getSurfaceBoxGlobal() const = 0;

    // nullopt if no view presents the surface
    virtual std::optional<SSurfaceHostVisibility> visibility() const = 0;

    // for a window's main surface: the window's app id and the global of its monitor
    virtual std::string           windowAppID() const  = 0;
    virtual SP<CWLOutputProtocol> windowOutput() const = 0;

    // maps a point from the client's buffer to surface-local coordinates, they differ for scaled xwayland windows
    virtual Vector2D bufferToSurfaceLocal(const Vector2D& buffer) const = 0;
};
