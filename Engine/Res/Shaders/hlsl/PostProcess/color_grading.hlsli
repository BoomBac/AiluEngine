#ifndef AILU_COLOR_GRADING_HLSLI
#define AILU_COLOR_GRADING_HLSLI

// Contract: exposed, scene-linear Rec.709/D65 RGB in; scene-linear HDR RGB out. No exposure or output encoding here.
// This is an artistic analytic grade, not OCIO or a display transform. Values above 1 remain available to the tonemapper.
// Each neutral stage bypasses its arithmetic, including clamps, so an enabled neutral grade is an exact identity.
static const float kGradingMiddleGray = 0.18;

float GradingLuminance(float3 color)
{
    return max(dot(color, float3(0.2126, 0.7152, 0.0722)), 0.0);
}

float3 GradingWhiteBalance(float3 color, float4 white_balance)
{
    if (white_balance.w == 0.0)
    {
        return color;
    }
    // M = Bradford_XYZ_to_LMS * linear_Rec709_to_XYZ. Column vectors: mul(M, RGB).
    // Linear Bradford adaptation: M^-1 * diag(target_white_LMS / D65_LMS) * M * RGB.
    // CPU computes the illuminant ratio once per draw. Reference: ICC.1:2022 Annex E (linear Bradford).
    // https://www.color.org/specifications/ICC.1-2022-05.pdf
    const float3x3 rgb_to_lms = float3x3(
        0.422725293, 0.491345324, 0.027357945,
        0.055699777, 0.961534051, 0.023183810,
        0.021382644, 0.087641868, 0.980508133);
    const float3x3 lms_to_rgb = float3x3(
         2.538044517, -1.293276998, -0.040236884,
        -0.146004058,  1.116648306, -0.022329026,
        -0.042298510, -0.071607220,  1.022752688);
    return mul(lms_to_rgb, mul(rgb_to_lms, color) * white_balance.rgb);
}

float3 GradingColorFilter(float3 color, float3 color_filter)
{
    return color * color_filter; // Linear RGB coefficients, white = identity; no sRGB conversion.
}

float3 GradingContrast(float3 color, float contrast)
{
    if (contrast == 1.0)
    {
        return color;
    }
    // EV = log2(Y / 0.18); Y' = 0.18 * 2^(EV * contrast). Scale all channels equally to retain chromaticity.
    // An epsilon toe avoids log(0)/division by zero. Scale the original RGB so exact black remains black.
    // Contrast 0 collapses nonblack luminance towards middle gray; it does not replace black by gray.
    const float luminance = max(GradingLuminance(color), 1e-6);
    const float adjusted = kGradingMiddleGray * exp2(log2(luminance / kGradingMiddleGray) * contrast);
    return color * (adjusted / luminance);
}

float3 GradingSaturation(float3 color, float saturation)
{
    if (saturation == 1.0)
    {
        return color;
    }
    return lerp(GradingLuminance(color).xxx, color, saturation);
}

float3 GradingLift(float3 color, float3 lift, float shadow_weight)
{
    // Signed shadow offset in middle-gray units. The squared mask vanishes as HDR brightness grows.
    return color + kGradingMiddleGray * lift * shadow_weight;
}

float3 GradingGamma(float3 color, float3 gamma, float midtone_weight)
{
    // Gamma here means RGB MIDTONE BRIGHTNESS, not a transfer-function exponent or the output Gamma control.
    // Add log2(gamma) stops under a bell-shaped luminance mask, then return to linear by multiplication.
    // This has no 0..1 input assumption, is identity at gamma=1 and approaches identity for black/bright highlights.
    return color * exp2(log2(gamma) * midtone_weight);
}

float3 GradingGain(float3 color, float3 gain, float highlight_weight)
{
    return color * lerp(1.0.xxx, gain, highlight_weight);
}

float3 GradingLiftGammaGain(float3 color, float3 lift, float3 gamma, float3 gain)
{
    if (all(lift == 0.0) && all(gamma == 1.0) && all(gain == 1.0))
    {
        return color;
    }
    // Use one pre-LGG luminance for all three masks to avoid RGB-dependent boundaries and parameter feedback.
    // t=Y/(Y+0.18): black=0, middle gray=0.5, unbounded HDR tends to 1. The masks partition unity.
    const float luminance = GradingLuminance(color);
    const float t = luminance / (luminance + kGradingMiddleGray);
    const float shadow_weight = (1.0 - t) * (1.0 - t);
    const float midtone_weight = 2.0 * t * (1.0 - t);
    const float highlight_weight = t * t;
    // Normalize the midtone bell to 1 at middle gray. Lift can raise black intentionally.
    color = GradingLift(color, lift, shadow_weight);
    color = GradingGamma(color, gamma, 2.0 * midtone_weight);
    return GradingGain(color, gain, highlight_weight);
}

float3 ApplyColorGrading(float3 color, float4 white_balance, float3 color_filter, float saturation, float contrast,
                        float3 lift, float3 gamma, float3 gain)
{
    // Preserve even signed input exactly for a completely neutral grade (matrix roundoff/clamps must not change it).
    if (white_balance.w == 0.0 && all(color_filter == 1.0) && saturation == 1.0 && contrast == 1.0 &&
        all(lift == 0.0) && all(gamma == 1.0) && all(gain == 1.0))
    {
        return color;
    }
    color = GradingWhiteBalance(color, white_balance);
    color = GradingColorFilter(color, color_filter);
    // Bradford can produce out-of-gamut negative channels. Restrict to physical nonnegative light before log luminance.
    color = GradingContrast(max(color, 0.0), contrast);
    color = GradingSaturation(color, saturation);
    color = GradingLiftGammaGain(max(color, 0.0), lift, gamma, gain);
    // Only the lower boundary is constrained; never saturate HDR here. The selected tonemapper owns highlight compression.
    return max(color, 0.0);
}

#endif
