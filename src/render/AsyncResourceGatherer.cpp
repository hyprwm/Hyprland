#include "AsyncResourceGatherer.hpp"

UP<Hyprgraphics::CAsyncResourceGatherer>& Render::asyncResourceGatherer() {
    static UP<Hyprgraphics::CAsyncResourceGatherer> p;
    return p;
}
