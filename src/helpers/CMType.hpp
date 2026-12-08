#pragma once

#include <cstdint>
#include <string>
#include <optional>

namespace NCMType {
    enum eCMType : uint8_t {
        CM_AUTO = 0, // subject to change. srgb for 8bpc, wide for 10bpc if supported
        CM_SRGB,     // default, sRGB primaries
        CM_WIDE,     // wide color gamut, BT2020 primaries
        CM_EDID,     // primaries from edid (known to be inaccurate)
        CM_HDR,      // wide color gamut and HDR PQ transfer function
        CM_HDR_EDID, // same as CM_HDR with edid primaries
        CM_DCIP3,    // movie theatre with greenish white point
        CM_DP3,      // applle P3 variant with blueish white point
        CM_ADOBE,    // adobe colorspace
    };

    std::optional<eCMType> fromString(const std::string cmType);
    std::string            toString(eCMType cmType);

    // HDR presets commit PQ metadata (SCDC) and drive the output into HDR state.
    // On an output without an active 10-bit format that combination black-screens
    // some panels (8-bit link carrying an HDR signal), so the commit is refused
    // until a 10-bit format is actually active on the output.
    bool shouldCommitHDR(eCMType cmType, bool enabled10bit);

    // Auto-HDR may only take over a surface when the output can actually
    // commit HDR (active 10-bit format), or the surface's PQ content would be
    // committed as 8-bit SDR.
    bool shouldEnterAutoHDR(bool canAutoHDR, bool surfaceIsHDR, bool enabled10bit);
}
