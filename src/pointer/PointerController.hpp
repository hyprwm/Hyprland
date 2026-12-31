#pragma once

#include "../helpers/memory/Memory.hpp"
#include "../helpers/math/Math.hpp"
#include "../helpers/memory/ManagerRegistry.hpp"

namespace Pointer {
    class CPointerController : public Core::Manager<> {
      public:
        void warpTo(const Vector2D& point, bool force = false) const;
    };

    UP<CPointerController>& pointerController();
}