#include "Overlay.hpp"
#include "../config/ConfigValue.hpp"
#include "../config/shared/animation/AnimationTree.hpp"
#include "../desktop/state/FocusState.hpp"
#include "../event/EventBus.hpp"
#include "../animation/AnimationManager.hpp"
#include "../render/Renderer.hpp"
#include "../render/pass/BorderPassElement.hpp"
#include "../render/pass/RectPassElement.hpp"
#include "../render/pass/TexPassElement.hpp"
#include "../state/MonitorState.hpp"
#include "../output/Damage.hpp"
#include "../desktop/view/LayerArrangement.hpp"
#include "../eventLoop/EventLoopManager.hpp"

#include <algorithm>
#include <format>

using namespace Hyprutils::Animation;
using namespace ErrorOverlay;

static std::string takeFirstNLines(const std::string& text, size_t lines) {
    if (lines <= 0)
        return "";

    size_t begin = 0;
    size_t count = 1;
    while (count < lines) {
        const auto nlPos = text.find('\n', begin);
        if (nlPos == std::string::npos)
            return text;

        begin = nlPos + 1;
        ++count;
    }

    const auto cutPos = text.find('\n', begin);
    return cutPos == std::string::npos ? text : text.substr(0, cutPos);
}

static std::string buildVisibleText(const std::string& text, size_t lineLimit) {
    const size_t lineCount    = 1 + std::ranges::count(text, '\n');
    const size_t visibleLines = std::max<size_t>(0, std::min(lineCount, lineLimit));

    std::string  visibleText = takeFirstNLines(text, visibleLines);
    if (visibleLines < lineCount) {
        if (!visibleText.empty())
            visibleText += '\n';

        visibleText += std::format("({} more...)", lineCount - visibleLines);
    }

    return visibleText;
}

UP<COverlay>& ErrorOverlay::overlay() {
    static UP<COverlay> p;
    return p;
}

COverlay::COverlay() {
    Animation::mgr()->createAnimation(0.f, m_fadeOpacity, Config::animationTree()->getAnimationPropertyConfig("fadeIn"), AVARDAMAGE_NONE);

    m_listeners.monitorFocused = Event::bus()->m_events.monitor.focused.listen([this](PHLMONITOR mon) {
        if (!m_isCreated)
            return;

        Monitor::Damage::monitor(Desktop::focusState()->monitor());
        updateReservedArea(mon);
        m_monitorChanged = true;
    });

    m_listeners.monitorFocusedDeferred = Event::bus()->m_events.monitor.focused.listen([](PHLMONITOR mon) {
        EventLoop::mgr()->doLater([]() {
            if (!ErrorOverlay::overlay()->active())
                return;
            for (auto& m : State::monitorState()->monitors()) {
                Desktop::View::arrangeLayersForMonitor(m->m_id);
            }
        });
    });

    m_listeners.renderPre = Event::bus()->m_events.render.pre.listen([this](PHLMONITOR mon) {
        if (!m_isCreated)
            return;

        if (m_fadeOpacity->isBeingAnimated() || m_monitorChanged)
            Monitor::Damage::box(m_damageBox);
    });
}

void COverlay::queueCreate(std::string message, const CHyprColor& color) {
    queueCreate(std::move(message), Config::CGradientValueData{color});
}

void COverlay::queueCreate(std::string message, const Config::CGradientValueData& gradient) {
    m_queued               = std::move(message);
    m_queuedBorderGradient = gradient;

    if (m_queuedBorderGradient.m_colors.empty())
        m_queuedBorderGradient.reset(CHyprColor(1.0, 50.0 / 255.0, 50.0 / 255.0, 1.0));
    else
        m_queuedBorderGradient.updateColorsOk();
}

void COverlay::queueError(std::string err) {
    queueCreate(std::format("{}\nHyprland may not work correctly.", err), CHyprColor(1.0, 50.0 / 255.0, 50.0 / 255.0, 1.0));
}

void COverlay::createQueued() {
    if (m_isCreated && m_textTexture)
        m_textTexture.reset();

    m_fadeOpacity->setConfig(Config::animationTree()->getAnimationPropertyConfig("fadeIn"));
    m_fadeOpacity->setValueAndWarp(0.f);
    *m_fadeOpacity = 1.f;

    const auto PMONITOR = Desktop::focusState()->monitor();
    if (!PMONITOR)
        return;

    const float       SCALE    = PMONITOR->m_scale;
    const int         FONTSIZE = std::clamp(sc<int>(10.f * ((PMONITOR->m_transformedSize.x * SCALE) / 1920.f)), 8, 40);

    static auto       LINELIMIT    = CConfigValue<Config::INTEGER>("debug:error_limit");
    static auto       BAR_POSITION = CConfigValue<Config::INTEGER>("debug:error_position");
    static auto       FONT_FAMILY  = CConfigValue<Config::STRING>("misc:font_family");

    const bool        TOPBAR      = *BAR_POSITION == 0;
    const std::string visibleText = buildVisibleText(m_queued, *LINELIMIT);

    m_outerPad = 10.F * SCALE;

    const float barWidth     = std::max<float>(1.F, sc<float>(PMONITOR->m_transformedSize.x) - m_outerPad * 2.F);
    const float textMaxWidth = std::max<float>(1.F, barWidth - 2.F * (1.F + m_outerPad));

    m_textTexture = Render::renderer()->renderText(Hyprgraphics::CTextResource::STextResourceData{
        .text      = visibleText,
        .font      = *FONT_FAMILY,
        .fontSize  = sc<size_t>(FONTSIZE),
        .color     = CHyprColor(0.9, 0.9, 0.9, 1.0).asRGB(),
        .maxSize   = Vector2D{textMaxWidth, -1.F},
        .ellipsize = false,
        .wrap      = true,
    });

    m_textSize = m_textTexture ? m_textTexture->m_size : Vector2D{};

    m_lastHeight  = std::max<float>(3.F, sc<float>(m_textSize.y) + 3.F);
    m_radius      = std::min<float>(m_outerPad, std::max<float>(0.F, m_lastHeight / 2.F - 1.F));
    m_textOffsetX = 1.F + m_radius;
    m_textOffsetY = 1.F;

    m_damageBox = {
        sc<int>(PMONITOR->m_position.x),
        sc<int>(PMONITOR->m_position.y + (TOPBAR ? 0 : PMONITOR->m_transformedSize.y - (m_lastHeight + m_outerPad * 2.F))),
        sc<int>(PMONITOR->m_transformedSize.x),
        sc<int>(m_lastHeight + m_outerPad * 2.F),
    };

    m_borderGradient = m_queuedBorderGradient;

    m_isCreated     = true;
    m_queued        = "";
    m_queuedDestroy = false;

    Monitor::Damage::monitor(PMONITOR);

    updateReservedArea(PMONITOR);
}

void COverlay::updateReservedArea(PHLMONITOR monitor) {
    static auto                              BAR_POSITION = CConfigValue<Config::INTEGER>("debug:error_position");

    const bool                               TOPBAR = *BAR_POSITION == 0;

    std::vector<std::pair<PHLMONITOR, CBox>> oldUsableAreas;
    for (const auto& m : State::monitorState()->monitors()) {
        oldUsableAreas.emplace_back(m, m->logicalBoxMinusReserved());
        m->m_reservedArea.resetType(Desktop::RESERVED_DYNAMIC_TYPE_ERROR_BAR);
    }

    if (monitor) {
        const auto RESERVED = (m_lastHeight + m_outerPad) / monitor->m_scale;
        monitor->m_reservedArea.addType(Desktop::RESERVED_DYNAMIC_TYPE_ERROR_BAR, Vector2D{0.0, TOPBAR ? RESERVED : 0.0}, Vector2D{0.0, !TOPBAR ? RESERVED : 0.0});
    }

    for (const auto& [m, oldUsable] : oldUsableAreas) {
        if (m->logicalBoxMinusReserved() != oldUsable)
            Monitor::Damage::monitor(m);

        Desktop::View::arrangeLayersForMonitor(m->m_id);
    }
}

void COverlay::draw(Render::CRenderContext& ctx) {
    if (!m_isCreated || !m_queued.empty()) {
        if (!m_queued.empty())
            createQueued();
        return;
    }

    if (m_queuedDestroy) {
        if (!m_fadeOpacity->isBeingAnimated()) {
            if (m_fadeOpacity->value() == 0.f) {
                m_queuedDestroy = false;
                m_textTexture.reset();
                m_textSize  = {};
                m_outerPad  = 0.F;
                m_radius    = 0.F;
                m_isCreated = false;
                m_queued    = "";

                updateReservedArea(nullptr);

                return;
            } else {
                m_fadeOpacity->setConfig(Config::animationTree()->getAnimationPropertyConfig("fadeOut"));
                *m_fadeOpacity = 0.f;
            }
        }
    }

    const auto PMONITOR = ctx.m_data.pMonitor;
    if (!PMONITOR)
        return;

    static auto BAR_POSITION = CConfigValue<Config::INTEGER>("debug:error_position");
    const bool  TOPBAR       = *BAR_POSITION == 0;

    const float barWidth = std::max<float>(1.F, sc<float>(PMONITOR->m_transformedSize.x) - m_outerPad * 2.F);
    const float barY     = TOPBAR ? m_outerPad : PMONITOR->m_transformedSize.y - m_lastHeight - m_outerPad;
    const CBox  barBox   = {m_outerPad, barY, barWidth, m_lastHeight};

    m_damageBox.x      = sc<int>(PMONITOR->m_position.x);
    m_damageBox.width  = sc<int>(PMONITOR->m_transformedSize.x);
    m_damageBox.height = sc<int>(m_lastHeight + m_outerPad * 2.F);
    m_damageBox.y      = sc<int>(PMONITOR->m_position.y + (TOPBAR ? 0 : PMONITOR->m_transformedSize.y - m_damageBox.height));

    if (m_fadeOpacity->isBeingAnimated() || m_monitorChanged)
        Monitor::Damage::box(m_damageBox);

    m_monitorChanged = false;

    const float                 opacity = m_fadeOpacity->value();

    CRectPassElement::SRectData bgData;
    bgData.box   = barBox;
    bgData.color = CHyprColor(0.06, 0.06, 0.06, opacity);
    bgData.round = sc<int>(std::round(m_radius));
    ctx.m_pass.add(makeUnique<CRectPassElement>(std::move(bgData)));

    CBorderPassElement::SBorderData borderData;
    borderData.box        = barBox;
    borderData.grad1      = m_borderGradient;
    borderData.round      = sc<int>(std::round(m_radius));
    borderData.outerRound = sc<int>(std::round(m_radius));
    borderData.borderSize = 2;
    borderData.a          = opacity;
    ctx.m_pass.add(makeUnique<CBorderPassElement>(std::move(borderData)));

    if (m_textTexture) {
        CTexPassElement::SRenderData textData;
        textData.tex        = m_textTexture;
        textData.box        = {Vector2D{barBox.x + m_textOffsetX, barBox.y + m_textOffsetY}.round(), m_textSize};
        textData.a          = opacity;
        textData.clipRegion = CRegion(barBox.copy().expand(-1));

        ctx.m_pass.add(makeUnique<CTexPassElement>(std::move(textData)));
    }
}

void COverlay::destroy() {
    if (m_isCreated)
        m_queuedDestroy = true;
    else
        m_queued = "";
}

bool COverlay::active() {
    return m_isCreated;
}

float COverlay::height() {
    return m_lastHeight;
}
