#pragma once

#include "../helpers/memory/Memory.hpp"
#include "../helpers/Format.hpp"
#include "../helpers/cm/ColorRepresentation.hpp"

#include <span>
#include <vector>

namespace Aquamarine {
    struct SDMABUFAttrs;
}

namespace GPU {
    class ITexture;

    // Texture creation and device capabilities, for code below the renderer.
    class IGPUDevice {
      public:
        virtual ~IGPUDevice() = default;

        virtual SP<ITexture> createTexture(uint32_t drmFormat, uint8_t* pixels, uint32_t stride, const Vector2D& size, bool keepDataCopy = false, bool opaque = false) = 0;
        virtual SP<ITexture> createTexture(const Aquamarine::SDMABUFAttrs&, bool opaque = false, const NColorManagement::SColorRepresentation& representation = {})    = 0;
        virtual SP<ITexture> createTexture(std::span<const float> lut3D, size_t N)                                                                                     = 0;

        virtual std::vector<SDRMFormat> getDRMFormats()                         = 0;
        virtual std::vector<uint64_t>   getDRMFormatModifiers(DRMFormat format) = 0;
        virtual bool                    explicitSyncSupported()                 = 0;
        virtual bool                    isNvidia()                              = 0;
        virtual bool                    isIntel()                               = 0;
    };

    // The renderer is the device. Defined next to Render::renderer().
    WP<IGPUDevice> device();
}
