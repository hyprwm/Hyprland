#include <render/OpenGL.hpp>

#include <gtest/gtest.h>

TEST(Render, blurUVUsesDestinationBoxByDefault) {
    const auto UV = Render::GL::resolveBlurUV({100, 200, 300, 400}, {1920, 1080});

    EXPECT_DOUBLE_EQ(UV.x, 100.0 / 1920.0);
    EXPECT_DOUBLE_EQ(UV.y, 200.0 / 1080.0);
    EXPECT_DOUBLE_EQ(UV.w, 300.0 / 1920.0);
    EXPECT_DOUBLE_EQ(UV.h, 400.0 / 1080.0);
}

TEST(Render, blurUVUsesNormalSceneFramebuffer) {
    const CBox SCENE = {0, 0, 1080, 1920};
    const auto UV    = Render::GL::resolveBlurUV(SCENE, SCENE.size());

    EXPECT_DOUBLE_EQ(UV.x, 0.0);
    EXPECT_DOUBLE_EQ(UV.y, 0.0);
    EXPECT_DOUBLE_EQ(UV.w, 1.0);
    EXPECT_DOUBLE_EQ(UV.h, 1.0);
}

TEST(Render, blurUVUsesPartialNormalSceneFramebuffer) {
    const Vector2D TEXTURE_SIZE = {1080, 1920};
    const auto     UV           = Render::GL::resolveBlurUV({0, 0, 540, 1920}, TEXTURE_SIZE);

    EXPECT_DOUBLE_EQ(UV.x, 0.0);
    EXPECT_DOUBLE_EQ(UV.y, 0.0);
    EXPECT_DOUBLE_EQ(UV.w, 0.5);
    EXPECT_DOUBLE_EQ(UV.h, 1.0);
}

TEST(Render, blurUVRejectsInvalidFramebufferSize) {
    EXPECT_TRUE(Render::GL::resolveBlurUV({10, 20, 30, 40}, {}).empty());
}

TEST(Render, protocolBlurClipReturnsNulloptWhenFullyOutsideBox) {
    Render::SRenderModifData renderModif;
    const CBox               box{50, 100, 400, 300};
    const CRegion            outOfBounds{500, 500, 50, 50};

    const auto               resolved = Render::GL::resolveProtocolBlurClip({}, outOfBounds, box, 1.F, renderModif);
    EXPECT_FALSE(resolved.has_value());
}

TEST(Render, protocolBlurClipReturnsNulloptWhenEmptyRegion) {
    Render::SRenderModifData renderModif;
    const CBox               box{50, 100, 400, 300};
    const CRegion            baseClip{50, 100, 100, 100};

    // An active ext_background_effect_surface_v1 with an empty blur region must
    // disable blur even on popups/subsurfaces with a non-empty base clipRegion.
    EXPECT_FALSE(Render::GL::resolveProtocolBlurClip({}, {}, box, 1.F, renderModif).has_value());
    EXPECT_FALSE(Render::GL::resolveProtocolBlurClip(baseClip, {}, box, 1.F, renderModif).has_value());
}

TEST(Render, protocolBlurClipReturnsNulloptWhenDisjointFromBaseClip) {
    Render::SRenderModifData renderModif;
    const CBox               box{50, 100, 400, 300};
    const CRegion            baseClip{50, 100, 100, 100};
    const CRegion            protocolBlur{200, 100, 80, 50};

    const auto               resolved = Render::GL::resolveProtocolBlurClip(baseClip, protocolBlur, box, 1.F, renderModif);
    EXPECT_FALSE(resolved.has_value());
}

TEST(Render, protocolBlurClipScalesBeforeIntersectingMonitorBox) {
    Render::SRenderModifData renderModif;
    // 300x200 logical surface rendered at 2x monitor scale -> 600x400 pixel box.
    const CBox box{100, 200, 600, 400};
    // Logical x=400..450 lies outside the 300px logical surface even though 400 < 600.
    const CRegion outOfLogicalBounds{400, 0, 50, 50};

    EXPECT_FALSE(Render::GL::resolveProtocolBlurClip({}, outOfLogicalBounds, box, 2.F, renderModif).has_value());

    // Partially overlapping logical rect {250, 50, 100, 50} scales to {500, 100, 200, 100},
    // clips to {500, 100, 100, 100} in box-local pixel space, and translates to {600, 300, 100, 100}.
    const CRegion partialLogical{250, 50, 100, 50};
    const auto    resolved = Render::GL::resolveProtocolBlurClip({}, partialLogical, box, 2.F, renderModif);
    ASSERT_TRUE(resolved.has_value());
    EXPECT_TRUE(pixman_region32_equal(resolved->pixman(), CRegion{600, 300, 100, 100}.pixman()));
}

TEST(Render, protocolBlurClipIntersectsBaseClipAndAppliesRenderModif) {
    Render::SRenderModifData renderModif;
    renderModif.modifs.emplace_back(Render::SRenderModifData::eRenderModifType::RMOD_TYPE_TRANSLATE, Vector2D{10.0, 20.0});
    renderModif.enabled = true;

    const CBox    box{50, 100, 400, 300};
    const CRegion baseClip{70, 130, 80, 60};
    const CRegion protocolBlur{0, 0, 100, 80};

    // protocolBlur translates to {50, 100, 100, 80}, renderModif shifts by {10, 20} -> {60, 120, 100, 80},
    // intersected with baseClip {70, 130, 80, 60} -> {70, 130, 80, 60}.
    const auto resolved = Render::GL::resolveProtocolBlurClip(baseClip, protocolBlur, box, 1.F, renderModif);
    ASSERT_TRUE(resolved.has_value());
    EXPECT_TRUE(pixman_region32_equal(resolved->pixman(), CRegion{70, 130, 80, 60}.pixman()));
}
