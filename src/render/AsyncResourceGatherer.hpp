#pragma once

#include <hyprgraphics/resource/AsyncResourceGatherer.hpp>
#include <hyprgraphics/resource/resources/ImageResource.hpp>

#include "../helpers/memory/Memory.hpp"

namespace Render {
    UP<Hyprgraphics::CAsyncResourceGatherer>& asyncResourceGatherer();
}
