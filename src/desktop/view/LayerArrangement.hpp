#pragma once

#include "../../SharedDefs.hpp"

namespace Desktop::View {
    // positions the layer surfaces of a monitor and updates its reserved area
    void arrangeLayersForMonitor(const MONITORID& monitor);
}
