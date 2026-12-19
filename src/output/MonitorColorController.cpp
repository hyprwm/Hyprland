#include "MonitorColorController.hpp"
#include "Monitor.hpp"
#include "../config/ConfigValue.hpp"
#include "../debug/log/Logger.hpp"
#include "../desktop/rule/windowRule/WindowRuleApplicator.hpp"
#include "../desktop/view/window/Window.hpp"
#include "../fullscreen/FullscreenController.hpp"
#include "../render/Renderer.hpp"
#include "../i18n/Engine.hpp"
#include "../notification/NotificationOverlay.hpp"
#include "../protocols/ColorManagement.hpp"
#include "../protocols/core/Compositor.hpp"
#include "../protocols/types/ContentType.hpp"

#include <cstring>

using namespace Monitor;
using namespace NColorManagement;
using enum NContentType::eContentType;

static const hdr_output_metadata NO_HDR_METADATA = {.hdmi_metadata_type1 = hdr_metadata_infoframe{.eotf = 0}};

static hdr_output_metadata       createHDRMetadata(SImageDescription settings, PHLMONITOR monitor) {
    uint8_t eotf = 0;
    switch (settings.transferFunction) {
        case CM_TRANSFER_FUNCTION_GAMMA22:
        case CM_TRANSFER_FUNCTION_SRGB: eotf = 0; break; // used to send primaries and luminances to AQ. ignored for now
        case CM_TRANSFER_FUNCTION_ST2084_PQ: eotf = 2; break;
        case CM_TRANSFER_FUNCTION_EXT_LINEAR:
            eotf = 2;
            break; // should be Windows scRGB
        // case CM_TRANSFER_FUNCTION_HLG: eotf = 3; break; TODO check display capabilities first
        default: return NO_HDR_METADATA; // empty metadata for SDR
    }

    const auto toNits  = [](uint32_t value) { return sc<uint16_t>(std::min<uint32_t>(value, UINT16_MAX)); };
    const auto to16Bit = [](float value) { return sc<uint16_t>(std::round(std::clamp(value, 0.F, 1.F) * 50000)); };

    auto       colorimetry = settings.masteringPrimaries != SPCPRimaries{} ? settings.masteringPrimaries : settings.getPrimaries();
    auto       luminances  = settings.masteringLuminances.max > 0 ? settings.masteringLuminances :
                                                                    (settings.luminances != SImageDescription::SPCLuminances{} ?
                                                                         SImageDescription::SPCMasteringLuminances{.min = settings.luminances.min, .max = settings.luminances.max} :
                                                                         SImageDescription::SPCMasteringLuminances{.min = monitor->minLuminance(), .max = monitor->maxLuminance(10000)});

    LOG(Log::TRACE, "ColorManagement primaries {},{} {},{} {},{} {},{}", colorimetry.red.x, colorimetry.red.y, colorimetry.green.x, colorimetry.green.y, colorimetry.blue.x,
        colorimetry.blue.y, colorimetry.white.x, colorimetry.white.y);
    LOG(Log::TRACE, "ColorManagement min {}, max {}, cll {}, fall {}", luminances.min, luminances.max, settings.maxCLL, settings.maxFALL);
    return hdr_output_metadata{
        .metadata_type = 0,
        .hdmi_metadata_type1 =
            hdr_metadata_infoframe{
                .eotf          = eotf,
                .metadata_type = 0,
                .display_primaries =
                    {
                        {.x = to16Bit(colorimetry.red.x), .y = to16Bit(colorimetry.red.y)},
                        {.x = to16Bit(colorimetry.green.x), .y = to16Bit(colorimetry.green.y)},
                        {.x = to16Bit(colorimetry.blue.x), .y = to16Bit(colorimetry.blue.y)},
                    },
                .white_point                     = {.x = to16Bit(colorimetry.white.x), .y = to16Bit(colorimetry.white.y)},
                .max_display_mastering_luminance = toNits(luminances.max),
                .min_display_mastering_luminance = toNits(luminances.min * 10000),
                .max_cll                         = toNits(settings.maxCLL > 0 ? settings.maxCLL : monitor->maxCLL()),
                .max_fall                        = toNits(settings.maxFALL > 0 ? settings.maxFALL : monitor->maxFALL()),
            },
    };
}

static bool hdrMetadataEqual(const hdr_output_metadata& a, const hdr_output_metadata& b) {
    if (a.metadata_type != b.metadata_type)
        return false;

    static_assert(std::has_unique_object_representations_v<hdr_metadata_infoframe>);
    return std::memcmp(&a.hdmi_metadata_type1, &b.hdmi_metadata_type1, sizeof(a.hdmi_metadata_type1)) == 0;
}

static void applySurfaceHDRMetadata(SP<CWLSurfaceResource> surf, PHLMONITOR pMonitor, bool force) {
    const auto& CM = surf->m_colorManagement;

    if (CM->needsHdrMetadataUpdate()) {
        LOG(Log::INFO, "[CM] Recreating HDR metadata for surface");
        CM->setHDRMetadata(createHDRMetadata(CM->imageDescription(), pMonitor));
        force = true;
    }

    // changing blob causes a modeset, so try and skip it in cases where surface metadata is already applied
    if (force && !hdrMetadataEqual(CM->hdrMetadata(), pMonitor->m_output->state->state().hdrMetadata)) {
        LOG(Log::INFO, "[CM] Updating HDR metadata from surface");
        pMonitor->m_output->state->setHDRMetadata(CM->hdrMetadata());
    }
}

CMonitorColorController::CMonitorColorController(CMonitor* monitor) : m_monitor(monitor) {
    ;
}

void CMonitorColorController::invalidate() {
    m_previousFSWindow.reset();
}

void CMonitorColorController::markCTMDirty() {
    m_ctmUpdated = true;
}

bool CMonitorColorController::noShaderCTM() const {
    return m_noShaderCTM;
}

void CMonitorColorController::applyAutoHDR(bool wantHDR, bool configuredHDR) {
    const auto  pMonitor = m_monitor->m_self.lock();

    static auto PAUTOHDR = CConfigValue<Config::INTEGER>("render:cm_auto_hdr");

    const auto  DESC_TF     = pMonitor->m_imageDescription->value().transferFunction;
    const bool  DESC_IS_HDR = DESC_TF == CM_TRANSFER_FUNCTION_ST2084_PQ || DESC_TF == CM_TRANSFER_FUNCTION_EXT_LINEAR;
    if (!*PAUTOHDR || DESC_IS_HDR == wantHDR || (DESC_IS_HDR && configuredHDR))
        return;

    const auto targetCM = wantHDR ? pMonitor->getAutoHDRType() : pMonitor->m_cmType;
    LOG(Log::INFO, "[CM] Auto HDR: changing monitor cm to {}", sc<uint8_t>(targetCM));
    pMonitor->applyCMType(targetCM, pMonitor->m_sdrEotf);
    m_previousFSWindow.reset(); // trigger CTM update
}

void CMonitorColorController::apply() {
    const auto  pMonitor = m_monitor->m_self.lock();

    static auto PCT        = CConfigValue<Config::BOOL>("render:send_content_type");
    static auto PAUTOHDR   = CConfigValue<Config::INTEGER>("render:cm_auto_hdr");
    static auto PNONSHADER = CConfigValue<Config::INTEGER>("render:non_shader_cm");
    static auto PNSINTEROP = CConfigValue<Config::INTEGER>("render:non_shader_cm_interop");

    const bool  configuredHDR = (pMonitor->m_cmType == NCMType::CM_HDR_EDID || pMonitor->m_cmType == NCMType::CM_HDR);
    const bool  canAutoHDR    = *PAUTOHDR && pMonitor->m_activeMonitorRule.m_iccFile.empty();
    bool        wantHDR       = configuredHDR;

    // use primary WS when current WS is routed to overlay plane
    const auto  FULLSCREEN_WORKSPACE = Render::renderer()->shouldUseOverlay(pMonitor, pMonitor->m_activeWorkspace) ? pMonitor->m_activeWorkspace : pMonitor->getCurrentWorkspace();
    const auto  FULLSCREEN_WINDOW    = Fullscreen::controller()->getPresentedFullscreenModes(FULLSCREEN_WORKSPACE).internal == Fullscreen::FSMODE_FULLSCREEN ?
        Fullscreen::controller()->getPresentedFullscreenWindow(FULLSCREEN_WORKSPACE) :
        nullptr;

    if (pMonitor->supportsHDR()) {
        // HDR metadata determined by
        // HDR scRGB - monitor settings
        // HDR PQ surface & DS is active - surface settings

        bool       hdrIsHandled         = false;
        const auto ROOT_SURF            = FULLSCREEN_WINDOW ? FULLSCREEN_WINDOW->wlSurface()->resource() : nullptr;
        const auto SURF                 = ROOT_SURF ? ROOT_SURF->findWithCM() : nullptr;
        const bool SURF_HAS_CM          = SURF && SURF->m_colorManagement.valid() && SURF->m_colorManagement->hasImageDescription();
        const bool SURF_HDR_PASSTHROUGH = SURF_HAS_CM && SURF->m_colorManagement->isHDR() && SURF->m_colorManagement->isScanoutable();

        if (FULLSCREEN_WINDOW) {
            // we have a surface with image description
            if (SURF_HAS_CM) {
                const bool surfaceIsHDR = SURF->m_colorManagement->isHDR();
                wantHDR                 = configuredHDR || (canAutoHDR && surfaceIsHDR);
                if (FULLSCREEN_WINDOW && FULLSCREEN_WINDOW->m_ruleApplicator->noAutoHDR().valueOrDefault())
                    wantHDR = configuredHDR;
                if (SURF_HDR_PASSTHROUGH && !pMonitor->m_lastScanout.expired()) {
                    // DS HDR
                    // switch the monitor description now, otherwise the first composited frame after DS is rendered as sdr
                    applyAutoHDR(wantHDR, configuredHDR);
                    applySurfaceHDRMetadata(SURF, pMonitor, m_previousFSWindow != FULLSCREEN_WINDOW || m_needsHDRupdate);
                    m_hdrMetadataFromSurface = true;
                    m_hdrMetadataWindow      = FULLSCREEN_WINDOW;
                    hdrIsHandled             = true;
                    m_needsHDRupdate         = false;
                }
            }
        }

        if (!hdrIsHandled) {
            const bool HDR_CHANGED = pMonitor->inHDR() != wantHDR;

            applyAutoHDR(wantHDR, configuredHDR);

            const bool KEEP_SURFACE_METADATA =
                m_hdrMetadataFromSurface && wantHDR && pMonitor->inHDR() && FULLSCREEN_WINDOW && m_hdrMetadataWindow == FULLSCREEN_WINDOW && SURF_HDR_PASSTHROUGH;

            // keep surface metadata across DS drop-outs, but follow the surface if its image description changes meanwhile
            if (KEEP_SURFACE_METADATA)
                applySurfaceHDRMetadata(SURF, pMonitor, false);
            else {
                const auto WANTED  = wantHDR ? createHDRMetadata(pMonitor->m_imageDescription->value(), pMonitor) : NO_HDR_METADATA;
                const auto CURRENT = pMonitor->m_output->state->state().hdrMetadata;

                // Required in order to clear stale HDR metadata
                const bool INITIAL_SDR          = !m_needsHDRupdate && !wantHDR;
                const bool HDR_METADATA_CHANGED = wantHDR && !hdrMetadataEqual(WANTED, CURRENT);

                if (HDR_CHANGED || INITIAL_SDR || m_hdrMetadataFromSurface || HDR_METADATA_CHANGED) {
                    LOG(Log::INFO, wantHDR ? "[CM] Updating HDR metadata from monitor" : "[CM] Restoring SDR mode");
                    pMonitor->m_output->state->setHDRMetadata(WANTED);
                    m_hdrMetadataFromSurface = false;
                    m_hdrMetadataWindow.reset();
                }
            }

            m_needsHDRupdate = true;
        }
    } else if (pMonitor->inHDR()) {
        LOG(Log::INFO, "[CM] HDR isn't supported anymore, restoring SDR mode");
        pMonitor->m_output->state->setHDRMetadata(NO_HDR_METADATA);
        m_hdrMetadataFromSurface = false;
        m_hdrMetadataWindow.reset();
    }

    const bool needsWCG = pMonitor->wantsWideColor();
    if (pMonitor->m_output->state->state().wideColorGamut != needsWCG) {
        LOG(Log::TRACE, "Setting wide color gamut {}", needsWCG ? "on" : "off");
        pMonitor->m_output->state->setWideColorGamut(needsWCG);

        // FIXME do not trust enabled10bit, auto switch to 10bit and back if needed
        if (needsWCG && !pMonitor->m_enabled10bit) {
            LOG(Log::WARN, "Wide color gamut is enabled but the display is not in 10bit mode");
            static bool shown = false;
            if (!shown) {
                Notification::overlay()->addNotification(I18n::i18nEngine()->localize(I18n::TXT_KEY_NOTIF_WIDE_COLOR_NOT_10B, {{"name", pMonitor->m_name}}), CHyprColor{}, 15000,
                                                         ICON_WARNING);
                shown = true;
            }
        }
    }

    if (*PCT)
        pMonitor->m_output->state->setContentType(NContentType::toDRM(FULLSCREEN_WINDOW ? FULLSCREEN_WINDOW->getContentType() : CONTENT_TYPE_NONE));

    const auto FS_DESC    = FULLSCREEN_WINDOW ? pMonitor->getFSImageDescription() : std::nullopt;
    const auto FS_DESC_ID = FS_DESC.has_value() ? FS_DESC.value()->id() : 0;

    if (FULLSCREEN_WINDOW != m_previousFSWindow || FS_DESC_ID != m_previousFSDescId || (!FULLSCREEN_WINDOW && m_noShaderCTM) || m_ctmUpdated) {
        const bool INTEROP  = (*PNSINTEROP == 1 || (*PNSINTEROP == 2 && FULLSCREEN_WINDOW && FULLSCREEN_WINDOW->getContentType() == CONTENT_TYPE_NONE));
        bool       resetCTM = !FULLSCREEN_WINDOW;
        if (FULLSCREEN_WINDOW) {
            if (*PNONSHADER == CM_NS_IGNORE)
                resetCTM = true;
            else if (pMonitor->needsCM() && pMonitor->canNoShaderCM(!pMonitor->m_lastScanout.expired()) && FS_DESC.has_value() &&
                     (*PNONSHADER != CM_NS_ONDEMAND || !pMonitor->m_lastScanout.expired())) {
                LOG(Log::INFO, "[CM] Updating fullscreen CTM");
                m_noShaderCTM   = true;
                m_ctmUpdated    = false;
                auto conversion = FS_DESC.value()->getPrimaries()->convertMatrix(pMonitor->m_imageDescription->getPrimaries());
                if (pMonitor->m_ctm != Mat3x3::identity() && INTEROP) {
                    const auto&                          ctm    = pMonitor->m_ctm.getMatrix();
                    std::array<std::array<double, 3>, 3> values = {
                        {
                            {ctm[0], ctm[1], ctm[2]},
                            {ctm[3], ctm[4], ctm[5]},
                            {ctm[6], ctm[7], ctm[8]},
                        },
                    };
                    conversion = conversion * Hyprgraphics::CMatrix3(values);
                }
                const auto mat = conversion.mat();
                // clang-format off
                const std::array<float, 9> CTM = {
                    mat[0][0], mat[0][1], mat[0][2], //
                    mat[1][0], mat[1][1], mat[1][2], //
                    mat[2][0], mat[2][1], mat[2][2], //
                };
                // clang-format on
                pMonitor->m_output->state->setCTM(CTM);
            } else if (!INTEROP && pMonitor->m_ctm != Mat3x3::identity()) {
                LOG(Log::INFO, "[CM] Setting identity CTM");
                m_noShaderCTM = true;
                m_ctmUpdated  = false;

                pMonitor->m_output->state->setCTM(Mat3x3::identity());
            } else
                resetCTM = true;
        }

        if (resetCTM && m_noShaderCTM) {
            LOG(Log::INFO, "[CM] No fullscreen CTM, restoring previous one");
            m_noShaderCTM = false;
            m_ctmUpdated  = true;
        }
    }

    if (m_ctmUpdated && !m_noShaderCTM) {
        m_ctmUpdated = false;
        pMonitor->m_output->state->setCTM(pMonitor->m_ctm);
    }

    // the fullscreen surface's preferred description depends on prefersHDRFor(), see getPreferredImageDescription()
    if (PROTO::colorManagement) {
        const auto AUTO_HDR_WINDOW = pMonitor->prefersHDRFor(FULLSCREEN_WINDOW) ? FULLSCREEN_WINDOW : nullptr;
        if (AUTO_HDR_WINDOW != m_autoHDRWindow) {
            m_autoHDRWindow = AUTO_HDR_WINDOW;
            PROTO::colorManagement->recheckFeedbacks();
        }
    }

    m_previousFSWindow = FULLSCREEN_WINDOW;
    m_previousFSDescId = FS_DESC_ID;
}
