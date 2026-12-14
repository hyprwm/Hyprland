#ifndef ALLOW_INCLUDES
#define ALLOW_INCLUDES
#extension GL_ARB_shading_language_include : enable
#endif
#include "constants.h"

const mat3 BT2020toLMS = mat3( //
    0.3592, -0.1922, 0.0070,   //
    0.6976, 1.1004, 0.0749,    //
    -0.0358, 0.0755, 0.8434    //
);
//const mat3 LMStoBT2020 = inverse(BT2020toLMS);
const mat3 LMStoBT2020 = mat3(                                                //
    2.0701800566956135096, 0.36498825003265747974, -0.049595542238932107896,  //
    -1.3264568761030210255, 0.68046736285223514102, -0.049421161186757487412, //
    0.20661600684785517081, -0.045421753075853231409, 1.1879959417328034394   //
);

// const mat3 ICtCpPQ = transpose(mat3(
//     2048.0, 2048.0, 0.0,
//     6610.0, -13613.0, 7003.0,
//     17933.0, -17390.0, -543.0
// ) / 4096.0);
const mat3 ICtCpPQ = mat3(                //
    0.5, 1.61376953125, 4.378173828125,   //
    0.5, -3.323486328125, -4.24560546875, //
    0.0, 1.709716796875, -0.132568359375  //
);
//const mat3 ICtCpPQInv = inverse(ICtCpPQ);
const mat3 ICtCpPQInv = mat3(                                                //
    1.0, 1.0, 1.0,                                                           //
    0.0086090370379327566, -0.0086090370379327566, 0.560031335710679118,     //
    0.11102962500302595656, -0.11102962500302595656, -0.32062717498731885185 //
);

// unused for now
// const mat3 ICtCpHLG = transpose(mat3(
//     2048.0, 2048.0, 0.0,
//     3625.0, -7465.0, 3840.0,
//     9500.0, -9212.0, -288.0
// ) / 4096.0);
// const mat3 ICtCpHLGInv = inverse(ICtCpHLG);

const mat3 BT2020toXYZ = mat3(                //
    0.6369580483, 0.2627002120, 0.0000000000, //
    0.1446169036, 0.6779980715, 0.0280726930, //
    0.1688809752, 0.0593017165, 1.0609850577  //
);
// const mat3 XYZtoBT2020 = inverse(BT2020toXYZ);
const mat3 XYZtoBT2020 = mat3(                  //
    1.7166511880, -0.6666843518, 0.0176398574,  //
    -0.3556707838, 1.6164812366, -0.0427706133, //
    -0.2533662814, 0.0157685458, 0.9421031212   //
);

// target primaries can be narrower than the content, e.g. an sRGB FP16 work buffer on an HDR output.
// Clipping in those would discard the colors outside of them, so use the display's container instead.
vec3 clipToLuminance(vec3 color, mat3 dstXYZ, float maxLuminance) {
    vec3 clipped = clamp(XYZtoBT2020 * (dstXYZ * color), vec3(0.0), vec3(maxLuminance));
    return inverse(dstXYZ) * (BT2020toXYZ * clipped);
}

vec4 tonemap(vec4 color, mat3 dstXYZ, float maxLuminance, float dstMaxLuminance, float dstRefLuminance, int tonemapMode) {
    if (maxLuminance < dstMaxLuminance * 1.01 || tonemapMode == 2)
        return vec4(clipToLuminance(color.rgb, dstXYZ, dstMaxLuminance), color[3]);

    mat3  toLMS   = BT2020toLMS * dstXYZ;
    mat3  fromLMS = inverse(dstXYZ) * LMStoBT2020;

    vec3  lms   = fromLinear(vec4((toLMS * color.rgb) / HDR_MAX_LUMINANCE, 1.0), CM_TRANSFER_FUNCTION_ST2084_PQ).rgb;
    vec3  ICtCp = ICtCpPQ * lms;

    float E         = pow(clamp(ICtCp[0], 0.0, 1.0), PQ_INV_M2);
    float luminance = pow((max(E - PQ_C1, 0.0)) / (PQ_C2 - PQ_C3 * E), PQ_INV_M1) * HDR_MAX_LUMINANCE;

    float newLuminance;
    if (tonemapMode == 3) {
        // suggested by LionHeartP
        newLuminance    = luminance;
        float kneeRatio = clamp(dstMaxLuminance / maxLuminance, 0.5, 0.85);
        float knee      = dstMaxLuminance * kneeRatio;
        if (luminance > knee) {
            float alpha  = (maxLuminance - dstMaxLuminance) / ((maxLuminance - knee) * (dstMaxLuminance - knee));
            newLuminance = knee + (luminance - knee) / (1.0 + alpha * (luminance - knee));
        }
    } else {
        float luminanceRatio = max(luminance / dstRefLuminance, 0.0);
        float srcScale       = maxLuminance / dstRefLuminance;
        float dstScale       = dstMaxLuminance / dstRefLuminance;
        float v              = (dstScale * (1.0 + srcScale) - srcScale) / pow(srcScale, 2.0);
        newLuminance         = (luminanceRatio * (1.0 + luminanceRatio * v) / (1.0 + luminanceRatio)) * dstRefLuminance;
    }

    E        = pow(clamp(newLuminance / HDR_MAX_LUMINANCE, 0.0, 1.0), PQ_M1);
    ICtCp[0] = pow((PQ_C1 + PQ_C2 * E) / (1.0 + PQ_C3 * E), PQ_M2);

    color = vec4(fromLMS * toLinear(vec4(ICtCpPQInv * ICtCp, 1.0), CM_TRANSFER_FUNCTION_ST2084_PQ).rgb * HDR_MAX_LUMINANCE, color[3]);

    return vec4(clipToLuminance(color.rgb, dstXYZ, dstMaxLuminance), color[3]);
}
