#include "Transformer.hpp"
#include "../../output/SurfaceDamage.hpp"

using namespace Render;

CBox Render::pixelBoxForLogical(const CBox& box, double scale) {
    return Monitor::pixelBoxForLogical(box, scale);
}

void IWindowTransformer::preWindowRender(CRenderContext& ctx, CSurfacePassElement::SRenderData* pRenderData) {
    ;
}

int IWindowTransformer::priority() const {
    return 0;
}

bool IWindowTransformer::active() const {
    return true;
}

bool IWindowTransformer::blocksDirectScanout() const {
    return active();
}

bool IWindowTransformer::allocatesOutputBuffer() const {
    return true;
}

CBox IWindowTransformer::transformedExtents(const CBox& currentBox) const {
    return currentBox;
}

CBox IWindowTransformer::sourceBoxForOutput(const CBox&, const CBox& inputBox) const {
    return inputBox;
}

CBox IWindowTransformer::transformBoxForDamage(const CBox& currentBox) const {
    return transformedExtents(currentBox);
}

void IWindowTransformer::amendTransformedRenderData(CRenderContext& ctx, const CBox& currentBox, SMotionBlurData* pMotionBlurData,
                                                    const Render::SWindowRenderPresentation& presentation) {
    ;
}
