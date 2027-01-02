#include "MonitorScene.hpp"

#include "../Renderer.hpp"
#include "../../event/EventBus.hpp"
#include "../../output/Monitor.hpp"

using namespace Render;

CMonitorScene::CMonitorScene(PHLMONITORREF monitor, IHyprRenderer::eRenderLayers layers) : m_monitor(monitor), m_layers(layers) {
    ;
}

void CMonitorScene::draw(CRenderContext& ctx, const Time::steady_tp& now) {
    const auto MONITOR = m_monitor.lock();
    if (!MONITOR)
        return;

    if (MONITOR->isMirror()) {
        Render::renderer()->blend(false);
        Render::renderer()->renderMirrored(ctx);
        Render::renderer()->blend(true);
        Event::bus()->m_events.render.stage.emit({RENDER_POST_MIRROR, MONITOR, ctx});
        return;
    }

    const CBox GEOMETRY = {0, 0, sc<int>(MONITOR->m_transformedSize.x), sc<int>(MONITOR->m_transformedSize.y)};
    Render::renderer()->renderWorkspace(ctx, MONITOR, MONITOR->m_activeWorkspace, now, GEOMETRY, m_layers);
    Render::renderer()->renderLockscreen(ctx, MONITOR, now, GEOMETRY);

    // Render IME above the lockscreen so it can be used to unlock the session.
    Render::renderer()->renderIME(ctx, MONITOR, now, GEOMETRY);
}
