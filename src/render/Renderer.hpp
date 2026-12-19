#pragma once

#include "../defines.hpp"
#include <cstdint>
#include <hyprgraphics/color/Color.hpp>
#include <hyprutils/math/Box.hpp>
#include <hyprutils/utils/ScopeGuard.hpp>
#include <list>
#include <optional>
#include <vector>
#include <utility>
#include "OpenGL.hpp"
#include "blur/Provider.hpp"
#include "./SyncFDManager.hpp"
#include "./pass/Pass.hpp"
#include "./pass/BorderPassElement.hpp"
#include "./pass/ClearPassElement.hpp"
#include "./pass/FramebufferElement.hpp"
#include "./pass/RectPassElement.hpp"
#include "./pass/RendererHintsPassElement.hpp"
#include "./pass/ShadowPassElement.hpp"
#include "./pass/SurfacePassElement.hpp"
#include "./pass/TexPassElement.hpp"
#include "./pass/TextureMatteElement.hpp"
#include "./pass/TransformedWindowPassElement.hpp"
#include "types.hpp"
#include "Context.hpp"
#include "../output/Monitor.hpp"
#include "../desktop/state/Fadeout.hpp"
#include "../desktop/view/LayerSurface.hpp"
#include "Renderbuffer.hpp"
#include "../helpers/time/Timer.hpp"
#include "../helpers/math/Math.hpp"
#include "../helpers/time/Time.hpp"
#include "../helpers/cm/ColorRepresentation.hpp"
#include "../../protocols/cursor-shape-v1.hpp"
#include "../desktop/view/Popup.hpp"
#include "Framebuffer.hpp"
#include "Texture.hpp"

#include <hyprgraphics/resource/resources/TextResource.hpp>
#include "../helpers/memory/ManagerRegistry.hpp"

namespace Event {
    class CEventBus;
}
namespace EventLoop {
    class CEventLoopManager;
}
namespace Render::GL {
    class CHyprOpenGLImpl;
}
namespace Config {
    class IConfigManager;
}

struct SMonitorRule;
class CInputPopup;
class IHLBuffer;
namespace EventLoop {
    class CEventLoopTimer;
}
class CToplevelExportProtocolManager;
namespace Input {
    class CInputManager;
}
namespace SessionLock {
    struct SSessionLockSurface;
}
struct SBackdropScope;
namespace Screenshare {
    class CScreenshareFrame;
};
namespace Pointer {
    class CPointerManager;
}

namespace Render {
    using CScopeGuard = Hyprutils::Utils::CScopeGuard;

    class IElementRenderer;
    class CRenderPass;
    class CMonitorScene;
    class IHyprRenderer;
    enum class eSceneMode : uint8_t;

    class CTempFramebufferScope {
      public:
        CTempFramebufferScope(IHyprRenderer& renderer, CRenderContext& ctx, SP<IFramebuffer> fb);
        ~CTempFramebufferScope();
        CTempFramebufferScope(const CTempFramebufferScope&)            = delete;
        CTempFramebufferScope& operator=(const CTempFramebufferScope&) = delete;

      private:
        IHyprRenderer&               m_renderer;
        CRenderContext&              m_ctx;
        SP<IFramebuffer>             m_oldFB;
        bool                         m_hasBackend = false;
        GL::CFramebufferBindingGuard m_bindings;
    };

    class IHyprRenderer : public Core::Manager<Event::CEventBus, EventLoop::CEventLoopManager, Render::GL::CHyprOpenGLImpl, Config::IConfigManager> {
      public:
        IHyprRenderer();
        virtual ~IHyprRenderer();

        enum eType : uint8_t {
            RT_GL = 1,
            RT_VK = 2,
        };

        enum eRenderLayers : uint8_t {
            RL_NONE   = 0,
            RL_BOTTOM = 1 << 0, // everything below regular windows + pre blur
            RL_NORMAL = 1 << 1, // regular windows
            RL_TOP    = 1 << 2, // everything above regular windows

            RL_ALL     = RL_BOTTOM | RL_NORMAL | RL_TOP,
            RL_PRIMARY = RL_BOTTOM | RL_NORMAL,
            RL_OVERLAY = RL_TOP,
        };

        virtual eType                   type() = 0;
        WP<Render::GL::CHyprOpenGLImpl> glBackend();

        void                            renderMonitor(PHLMONITOR pMonitor, bool commit = true);
        void                            arrangeLayersForMonitor(const MONITORID&);
        void                            damageSurface(SP<CWLSurfaceResource>, double, double, double scale = 1.0);
        void                            damageWindow(PHLWINDOW, bool forceFull = false);
        void                            damageBox(const CBox&, bool skipFrameSchedule = false);
        void                            damageBox(const int& x, const int& y, const int& w, const int& h);
        void                            damageRegion(const CRegion&);
        void                            damageMonitor(PHLMONITOR);
        void                            damageMirrorsWith(PHLMONITOR, const CRegion&);
        bool                            shouldRenderWindow(PHLWINDOW, PHLMONITOR);
        bool                            shouldRenderWindow(PHLWINDOW);
        bool                            shouldRenderMonitor(PHLMONITOR);
        void                            ensureCursorRenderingMode();
        bool                            shouldRenderCursor();
        void                            setCursorHidden(bool hide);

        void                            ensureLockTexturesRendered(bool load);
        void                            renderLockscreen(CRenderContext& ctx, PHLMONITOR pMonitor, const Time::steady_tp& now, const CBox& geometry);
        void                            setCursorSurface(SP<Desktop::View::CWLSurface> surf, int hotspotX, int hotspotY, bool force = false);
        void                            setCursorFromName(const std::string& name, bool force = false);
        void                            onRenderbufferDestroy(IRenderbuffer* rb);
        bool                            isNvidia();
        bool                            isIntel();
        bool                            isSoftware();
        bool                            isMgpu();
        void                            addWindowToRenderUnfocused(PHLWINDOW window);
        SP<IFramebuffer>                makeSnapshotFB(PHLWINDOW);
        SP<IFramebuffer>                makeSnapshotFB(PHLWINDOW, eSceneMode mode);
        SP<IFramebuffer>                makeSnapshotFB(PHLLS);
        SP<IFramebuffer>                makeSnapshotFB(WP<Desktop::View::CPopup>);
        SP<IFramebuffer>                makeSnapshotFB(WP<Desktop::View::CPopup>, eSceneMode mode);
        void                            renderFadeouts(CRenderContext& ctx, PHLMONITOR monitor, Desktop::eFadeoutPlane plane, PHLWORKSPACE workspace = nullptr);
        bool                            beginFullFakeRender(PHLMONITOR pMonitor, CRegion& damage, SP<IFramebuffer> fb);
        bool                            beginRenderToBuffer(PHLMONITOR pMonitor, CRegion& damage, SP<IHLBuffer> buffer, bool simple = false);
        virtual void                    startRenderPass(CRenderContext& ctx) {
            ;
        };
        virtual SRenderResult               endRender(const std::function<void()>& renderingDoneCallback = {}) = 0;
        virtual void                        submitImplicitSync()                                               = 0;
        virtual void                        abortRender();
        virtual void                        syncPendingBufferUses();
        CRenderContext&                     context();

        NColorManagement::PImageDescription workBufferImageDescription(CRenderContext& ctx);

        void                                setSurfaceScanoutMode(SP<CWLSurfaceResource> surface, PHLMONITOR monitor); // nullptr monitor resets

        void                                initiateManualCrash();

        bool                                m_crashingInProgress = false;
        float                               m_crashingDistort    = 0.5f;
        wl_event_source*                    m_crashingLoop       = nullptr;
        wl_event_source*                    m_cursorTicker       = nullptr;

        struct SCursorData {
            int                                          hotspotX      = 0;
            int                                          hotspotY      = 0;
            wpCursorShapeDeviceV1Shape                   shape         = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT;
            wpCursorShapeDeviceV1Shape                   shapePrevious = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT;
            CTimer                                       switchedTimer;
            std::optional<SP<Desktop::View::CWLSurface>> surf;
            std::string                                  name;
        };

        const SCursorData&     lastCursorData() const;
        void                   forgetCursorSurface(const Desktop::View::CWLSurface* surf);

        static void            addPassElement(CRenderContext& ctx, UP<IPassElement>&& element);
        static CRenderPass&    currentPass(CRenderContext& ctx);
        static UP<CScopeGuard> redirectPass(CRenderContext& ctx, CRenderPass* pass);

        SP<ITexture> renderSplash(const std::function<SP<ITexture>(const int, const int, unsigned char* const)>& handleData, const int fontSize, const int maxWidth = 1024,
                                  const int maxHeight = 1024);
        CHyprColor   getConvertedColor(CRenderContext& ctx, const CHyprColor& color);

        virtual SP<IRenderbuffer> getOrCreateRenderbuffer(SP<Aquamarine::IBuffer> buffer,
                                                          uint32_t                fmt); // TODO? move to protected and fix CPointerManager::renderHWCursorBuffer
        bool                      commitPendingAndDoExplicitSync(PHLMONITOR pMonitor, std::optional<Monitor::CDamageRing::CTransaction> damage = std::nullopt,
                                                                 const CRegion& renderedDamage = {}); // TODO? move to protected and fix CMonitorFrameScheduler::onPresented
        SP<ITexture>              screencopyDeniedTexture() const;
        uint                      failedAssetsCount() const;
        void                      requestScreenShaderReload();
        bool                      consumeScreenShaderReload(); // returns whether a reload was requested and clears the request
        CTimer                    m_globalTimer;

        void                      draw(CRenderContext& ctx, WP<IPassElement> element, const CRegion& damage = {});
        void                      draw(CRenderContext& ctx, const CBorderPassElement::SBorderData& data, const CRegion& damage = {});
        void                      draw(CRenderContext& ctx, const CClearPassElement::SClearData& data, const CRegion& damage = {});
        void                      draw(CRenderContext& ctx, const CFramebufferElement::SFramebufferElementData& data, const CRegion& damage = {});
        void                      draw(CRenderContext& ctx, const CRectPassElement::SRectData& data, const CRegion& damage = {});
        void                      draw(CRenderContext& ctx, const CRendererHintsPassElement::SData& data, const CRegion& damage = {});
        void                      draw(CRenderContext& ctx, const CShadowPassElement::SShadowData& data, const CRegion& damage = {});
        void                      draw(CRenderContext& ctx, const CSurfacePassElement::SRenderData& data, const CRegion& damage = {});
        void                      draw(CRenderContext& ctx, const CTexPassElement::SRenderData& data, const CRegion& damage = {});
        void                      draw(CRenderContext& ctx, const CTextureMatteElement::STextureMatteData& data, const CRegion& damage = {});
        virtual void              bindFB(CRenderContext& ctx, SP<IFramebuffer> fb);
        // Restores currentFB and physical bindings/viewport only, not other draw state.
        [[nodiscard]] CTempFramebufferScope bindTempFB(CRenderContext& ctx, SP<IFramebuffer> fb);
        virtual UP<ISyncFDManager>          createSyncFDManager()                                                                                                      = 0;
        virtual WP<IElementRenderer>        elementRenderer()                                                                                                          = 0;
        virtual SP<ITexture>                createStencilTexture(const int width, const int height)                                                                    = 0;
        virtual SP<ITexture>                createTexture(bool opaque = false)                                                                                         = 0;
        virtual SP<ITexture> createTexture(uint32_t drmFormat, uint8_t* pixels, uint32_t stride, const Vector2D& size, bool keepDataCopy = false, bool opaque = false) = 0;
        virtual SP<ITexture> createTexture(const Aquamarine::SDMABUFAttrs&, bool opaque = false, const NColorManagement::SColorRepresentation& representation = {})    = 0;
        virtual SP<ITexture> createTexture(const int width, const int height, unsigned char* const)                                                                    = 0;
        virtual SP<ITexture> createTexture(cairo_surface_t* cairo)                                                                                                     = 0;
        virtual SP<ITexture> createTexture(std::span<const float> lut3D, size_t N)                                                                                     = 0;
        virtual SP<ITexture> createTexture(const SP<Aquamarine::IBuffer> buffer, bool keepDataCopy = false);
        virtual SP<ITexture> renderText(const std::string& text, CHyprColor col, int pt, bool italic = false, const std::string& fontFamily = "", int maxWidth = 0,
                                        int weight = 400);
        virtual SP<ITexture> renderText(Hyprgraphics::CTextResource::STextResourceData&& data);
        SP<ITexture>         loadAsset(const std::string& filename);
        virtual bool         shouldUseNewBlurOptimizations(CRenderContext& ctx, PHLLS pLayer, PHLWINDOW pWindow);
        virtual bool         explicitSyncSupported()                                                                                                                            = 0;
        virtual bool         fp16Supported()                                                                                                                                    = 0;
        virtual std::vector<SDRMFormat> getDRMFormats()                                                                                                                         = 0;
        virtual std::vector<uint64_t>   getDRMFormatModifiers(DRMFormat format)                                                                                                 = 0;
        virtual SP<IFramebuffer>        createFB(const std::string& name = "")                                                                                                  = 0;
        virtual void                    disableScissor()                                                                                                                        = 0;
        virtual void                    blend(bool enabled)                                                                                                                     = 0;
        virtual void drawShadow(CRenderContext& ctx, const CBox& box, Math::SCornerRadii round, float roundingPower, int range, const Config::CGradientValueData& color, float a,
                                const SWindowRenderPresentation& presentation)                                                                                                  = 0;
        virtual void drawShadow(CRenderContext& ctx, const CBox& box, Math::SCornerRadii round, float roundingPower, int range, const Config::CGradientValueData& grad1,
                                const Config::CGradientValueData& grad2, float lerp, float a, const SWindowRenderPresentation& presentation)                                    = 0;
        virtual void drawGlow(CRenderContext& ctx, const CBox& box, Math::SCornerRadii round, float roundingPower, int range, const Config::CGradientValueData& color, float a) = 0;
        virtual void drawGlow(CRenderContext& ctx, const CBox& box, Math::SCornerRadii round, float roundingPower, int range, const Config::CGradientValueData& grad1,
                              const Config::CGradientValueData& grad2, float lerp, float a)                                                                                     = 0;
        virtual void setViewport(int x, int y, int width, int height)                                                                                                           = 0;

        bool         preBlurQueued(PHLMONITORREF pMonitor);
        bool         preBlurQueued(CRenderContext& ctx);
        SP<ITexture> getBlurTexture(CRenderContext& ctx);
        SP<IFramebuffer>         getWorkBuffer(CRenderContext& ctx, std::optional<Vector2D> size = std::nullopt);
        void                     sendFrameEventsToWorkspace(PHLMONITOR pMonitor, PHLWORKSPACE pWorkspace, const Time::steady_tp& now);

        void                     setProjectionType(CRenderContext& ctx, const Vector2D& fbSize);
        void                     setProjectionType(CRenderContext& ctx, eRenderProjectionType projectionType);
        Mat3x3                   getBoxProjection(CRenderContext& ctx, const CBox& box, std::optional<eTransform> transform = std::nullopt);
        Mat3x3                   projectBoxToTarget(CRenderContext& ctx, const CBox& box, std::optional<eTransform> transform = std::nullopt);

        SP<IFramebuffer>         blurMainFramebuffer(CRenderContext& ctx, float strength, const CRegion& originalDamage, const Render::SBlurContext& context = {});
        void                     beginBackdropScope(CRenderContext& ctx, SP<SBackdropScope> scope);
        void                     endBackdropScope(CRenderContext& ctx, SP<SBackdropScope> scope);
        virtual SP<IFramebuffer> blurFramebuffer(CRenderContext& ctx, SP<IFramebuffer> source, float strength, const CRegion& originalDamage,
                                                 const Render::SBlurContext& context = {})       = 0;
        virtual void             refreshBlurProvider()                                           = 0;
        virtual void             expandBlurDamage(CRegion& damage, float multiplier = 1.F) const = 0;
        virtual bool             blurProviderIsAnimated(CRenderContext& ctx) const               = 0;
        virtual bool             blurProviderRequiresLiveBlur() const                            = 0;
        void                     scheduleFrameForAnimatedBlur(CRenderContext& ctx, const CRegion& damage, bool usesPrecomputedBlur);
        void                     preBlurForCurrentMonitor(CRenderContext& ctx, const CRegion& fakeDamage);

        SCMSettings getCMSettings(CRenderContext& ctx, const NColorManagement::PImageDescription imageDescription, const NColorManagement::PImageDescription targetImageDescription,
                                  SP<CWLSurfaceResource> surface = nullptr, bool modifySDR = false, float sdrMinLuminance = -1.0f, int sdrMaxLuminance = -1,
                                  bool shouldUseSurface = false);
        virtual bool reloadShaders(const std::string& path = "") = 0;

      protected:
        CRenderContext            m_context;
        void                      finishRender();
        virtual void              renderOffToMain(CRenderContext& ctx, SP<IFramebuffer> off)                    = 0;
        virtual SP<IRenderbuffer> getOrCreateRenderbufferInternal(SP<Aquamarine::IBuffer> buffer, uint32_t fmt) = 0;
        void                      renderMirrored(CRenderContext& ctx);
        void                      setDamage(CRenderContext& ctx, const CRegion& damage_, std::optional<CRegion> finalDamage);
        // if RENDER_MODE_NORMAL, provided damage will be written to.
        // otherwise, it will be the one used.
        bool beginRender(PHLMONITOR pMonitor, CRegion& damage, eRenderMode mode = RENDER_MODE_NORMAL, SP<IHLBuffer> buffer = {}, SP<IFramebuffer> fb = nullptr, bool simple = false,
                         const SRenderOptions& options = {}, std::optional<Monitor::CDamageRing::CTransaction>* damageTransaction = nullptr);
        // the overlay ring transaction is deferred until the render finished, so the damage actually
        // drawn into the overlay buffer can be fed back into the ring before the commit
        void commitOverlayRender(PHLMONITOR pMonitor, const CRegion& drawnDamage);
        void abortOverlayRender();
        bool renderOverlayPass(PHLMONITOR pMonitor, const Time::steady_tp& now, const SRenderOptions& options = {});

        // overlay ring transaction, opened by beginRender(RENDER_MODE_TO_OVERLAY) and closed by
        // commitOverlayRender / abortOverlayRender once the pass has run
        std::optional<Monitor::CDamageRing::CTransaction> m_overlayTransaction;

        virtual bool                                      beginRenderInternal(CRenderContext& ctx, PHLMONITOR pMonitor, CRegion& damage, bool simple = false) {
            return false;
        };
        virtual bool beginFullFakeRenderInternal(CRenderContext& ctx, PHLMONITOR pMonitor, CRegion& damage, SP<IFramebuffer> fb, bool simple = false) {
            return false;
        };
        virtual void initRender() {};
        virtual bool initRenderBuffer(CRenderContext& ctx, SP<Aquamarine::IBuffer> buffer, uint32_t fmt) {
            return false;
        };

        SP<ITexture>         getBackground(CRenderContext& ctx, PHLMONITOR pMonitor);
        virtual SP<ITexture> getBlurTexture(PHLMONITORREF pMonitor);

        SP<ITexture>         m_lockDeadTexture;
        SP<ITexture>         m_lockDead2Texture;
        SP<ITexture>         m_lockDead3Texture;
        SP<ITexture>         m_lockTtyTextTexture;

        void                 handleFullscreenSettings(PHLMONITOR pMonitor);

        virtual bool         shouldUseOverlay(PHLMONITOR pMonitor, PHLWORKSPACE pWorkspace, bool isSolitary = false);

        // old private:
        void arrangeLayerArray(PHLMONITOR, const std::vector<PHLLSREF>&, bool, CBox*);
        void renderWorkspace(CRenderContext& ctx, PHLMONITOR pMonitor, PHLWORKSPACE pWorkspace, const Time::steady_tp& now, const CBox& geometry, eRenderLayers layers = RL_ALL);
        void renderWorkspace(CRenderContext& ctx, PHLWORKSPACE workspace, const Time::steady_tp& now, eSceneMode mode);
        void renderIME(CRenderContext& ctx, PHLMONITOR pMonitor, const Time::steady_tp& now, const CBox& geometry);
        void renderWorkspaceWindowsFullscreen(CRenderContext& ctx, PHLMONITOR, PHLWORKSPACE,
                                              const Time::steady_tp&); // renders workspace windows (fullscreen) (tiled, floating, pinned, but no special)
        void renderWorkspaceWindowsFullscreen(CRenderContext& ctx, PHLMONITOR, PHLWORKSPACE, const Time::steady_tp&, eSceneMode);
        void renderWorkspaceWindows(CRenderContext& ctx, PHLMONITOR, PHLWORKSPACE,
                                    const Time::steady_tp&); // renders workspace windows (no fullscreen) (tiled, floating, pinned, but no special)
        void renderWorkspaceWindows(CRenderContext& ctx, PHLMONITOR, PHLWORKSPACE, const Time::steady_tp&, eSceneMode);
        void renderAllClientsForWorkspace(CRenderContext& ctx, PHLMONITOR pMonitor, PHLWORKSPACE pWorkspace, const Time::steady_tp& now, const Vector2D& translate = {0, 0},
                                          const float& scale = 1.f, eRenderLayers layers = RL_ALL);
        void renderAllClientsForWorkspace(CRenderContext& ctx, PHLMONITOR pMonitor, PHLWORKSPACE pWorkspace, const Time::steady_tp& now, eSceneMode mode,
                                          const Vector2D& translate = {0, 0}, const float& scale = 1.f, eRenderLayers layers = RL_ALL);
        void renderWindow(CRenderContext& ctx, PHLWINDOW, PHLMONITOR, const SWindowRenderPresentation&, const Time::steady_tp&, bool, eRenderPassMode, bool ignorePosition = false,
                          bool standalone = false);
        void renderLayer(CRenderContext& ctx, PHLLS, PHLMONITOR, const Time::steady_tp&, bool popups = false, bool lockscreen = false, bool workspaceScene = false);
        void renderSessionLockSurface(CRenderContext& ctx, WP<SessionLock::SSessionLockSurface>, PHLMONITOR, const Time::steady_tp&);
        void renderDragIcon(CRenderContext& ctx, PHLMONITOR, const Time::steady_tp&);
        void renderIMEPopup(CRenderContext& ctx, CInputPopup*, PHLMONITOR, const Time::steady_tp&);
        void renderSessionLockPrimer(CRenderContext& ctx, PHLMONITOR pMonitor);
        void renderSessionLockMissing(CRenderContext& ctx, PHLMONITOR pMonitor);
        void renderBackground(CRenderContext& ctx, PHLMONITOR pMonitor);
        void requestBackgroundResource();
        std::string                       resolveAssetPath(const std::string& file);
        void                              initMissingAssetTexture();
        void                              initAssets();
        SP<ITexture>                      m_missingAssetTexture;
        ASP<Hyprgraphics::CImageResource> m_backgroundResource;
        bool                              m_backgroundResourceFailed = false;

        bool                              m_cursorHidden            = false;
        bool                              m_cursorHiddenByCondition = false;
        bool                              m_cursorHasSurface        = false;
        bool                              m_nvidia                  = false;
        bool                              m_intel                   = false;
        bool                              m_software                = false;
        bool                              m_mgpu                    = false;

        struct {
            bool hiddenOnTouch    = false;
            bool hiddenOnTablet   = false;
            bool hiddenOnTimeout  = false;
            bool hiddenOnKeyboard = false;
        } m_cursorHiddenConditions;

        std::vector<SP<IRenderbuffer>> m_renderbuffers;
        std::vector<PHLWINDOWREF>      m_renderUnfocused;
        SP<EventLoop::CEventLoopTimer> m_renderUnfocusedTimer;

        friend class CRenderPass;
        friend class Render::GL::CHyprOpenGLImpl;
        friend class Screenshare::CScreenshareFrame;
        friend class Input::CInputManager;
        friend class Pointer::CPointerManager;
        friend class Monitor::CMonitor;
        friend class CMonitorScene;

      private:
        SCursorData  m_lastCursorData;
        SP<ITexture> m_screencopyDeniedTexture;
        uint         m_failedAssetsNo = 0;

        bool         m_renderingMonitor   = false;
        bool         m_reloadScreenShader = true; // at launch it can be set

        struct {
            CHyprSignalListener keyboardKey;
            CHyprSignalListener mouseMove;
            CHyprSignalListener monitorFocused;
            CHyprSignalListener windowUpdateRules;
        } m_listeners;

        bool shouldRenderWindowInScene(PHLWINDOW window, PHLMONITOR monitor, PHLWORKSPACE workspace, eSceneMode mode);
        void renderMonitorBackground(CRenderContext& ctx, PHLMONITOR pMonitor, const Time::steady_tp& time, PHLWORKSPACE workspace, eSceneMode mode);
        void renderFadeouts(CRenderContext& ctx, PHLMONITOR monitor, Desktop::eFadeoutPlane plane, PHLWORKSPACE workspace, eSceneMode mode);
        bool bindOffMain(CRenderContext& ctx);
        void bindBackOnMain(CRenderContext& ctx);
    };

}

namespace Render {
    UP<IHyprRenderer>& renderer();
}
