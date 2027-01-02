#pragma once

#include "Scene.hpp"
#include "../Renderer.hpp"
#include "../../desktop/DesktopTypes.hpp"

namespace Render {
    class CMonitorScene : public IScene {
      public:
        explicit CMonitorScene(PHLMONITORREF monitor, IHyprRenderer::eRenderLayers layers = IHyprRenderer::RL_ALL);

        void draw(CRenderContext& ctx, const Time::steady_tp& now) override;

      private:
        PHLMONITORREF                m_monitor;
        IHyprRenderer::eRenderLayers m_layers = IHyprRenderer::RL_ALL;
    };
}
