#pragma once

#include "IHyprWindowDecoration.hpp"
#include "../../devices/IPointer.hpp"
#include <vector>
#include "../Texture.hpp"
#include <string>
#include "../../helpers/memory/Memory.hpp"

void refreshGroupBarGradients();

class CHyprGroupBarDecoration : public IHyprWindowDecoration {
  public:
    CHyprGroupBarDecoration(PHLWINDOW);
    virtual ~CHyprGroupBarDecoration() = default;

    virtual SDecorationPositioningInfo getPositioningInfo() override;

    virtual void                       onPositioningReply(const SDecorationPositioningReply& reply) override;

    virtual void                       draw(Render::CRenderContext& ctx, PHLMONITOR, float const& a, const Render::SWindowRenderPresentation& presentation) override;

    virtual eDecorationType            getDecorationType() override;

    virtual void                       updateWindow(PHLWINDOW) override;

    virtual void                       damageEntire() override;

    virtual bool                       onInputOnDeco(const eInputType, const Vector2D&, std::any = {}) override;

    virtual eDecorationLayer           getDecorationLayer() override;

    virtual uint64_t                   getDecorationFlags() override;

    virtual std::string                getDisplayName() override;

  private:
    CBox                      m_assignedBox = {0};

    PHLWINDOWREF              m_window;

    std::vector<PHLWINDOWREF> m_dwGroupMembers;

    float                     m_barWidth;
    float                     m_barHeight;

    std::optional<bool>       m_bLastVisibilityStatus;

    SP<Render::ITexture>      titleTexture(const std::string& title, bool active, bool locked, int maxWidth, float monitorScale);

    CBox                      assignedBoxGlobal();
    CBox                      assignedBoxGlobal(const Render::SWindowRenderPresentation& presentation);
    bool                      visible();

    bool                      onBeginWindowDragOnDeco(const Vector2D&);
    bool                      onEndWindowDragOnDeco(const Vector2D&, PHLWINDOW);
    bool                      onMouseButtonOnDeco(const Vector2D&, const IPointer::SButtonEvent&);
    bool                      onScrollOnDeco(const Vector2D&, const IPointer::SAxisEvent);

    // everything a rendered title depends on
    struct STitleTexKey {
        std::string title;
        std::string fontFamily;
        int         fontSize   = 0;
        int         fontWeight = 0;
        int         maxWidth   = 0;
        int64_t     color      = 0;

        bool        operator==(const STitleTexKey&) const = default;
    };

    struct STitleTex {
        STitleTexKey         key;
        SP<Render::ITexture> tex;
        bool                 used = false;
    };

    std::vector<STitleTex> m_titleTexs;
};
