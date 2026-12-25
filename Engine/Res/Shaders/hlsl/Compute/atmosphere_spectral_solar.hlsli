#ifndef AILU_ATMOSPHERE_SPECTRAL_SOLAR_HLSLI
#define AILU_ATMOSPHERE_SPECTRAL_SOLAR_HLSLI

// CIE 1931 2-degree CMFs and D65 illuminant, 360..830 nm at 10 nm interval:
// https://cie.co.at/datatable/cie-1931-colour-matching-functions-2-degree-observer
// https://cie.co.at/datatable/cie-standard-illuminant-d65
// Rayleigh lambda^-4 coefficient and 300 DU ozone cross sections are from the
// Bruneton reference demo: https://ebruneton.github.io/precomputed_atmospheric_scattering/atmosphere/demo/demo.cc.html
// Coefficients in inverse megametres. XYZ-to-linear-sRGB weights use D65 as the
// white-sun convention and are normalized per channel so vacuum returns white.
// The weights are signed: do not clamp individual wavelength contributions.
static const float2 kSolarSpectralExtinction[48] =
{
    float2(7.386331161e+1, 6.341320000e-3), // 360 nm
    float2(6.619602051e+1, 1.172606800e-3), // 370 nm
    float2(5.949827733e+1, 1.514393200e-3), // 380 nm
    float2(5.362661075e+1, 3.566186400e-3), // 390 nm
    float2(4.846171875e+1, 8.206098000e-3), // 400 nm
    float2(4.390392535e+1, 1.484836200e-2), // 410 nm
    float2(3.986957595e+1, 2.966448000e-2), // 420 nm
    float2(3.628816067e+1, 4.541567400e-2), // 430 nm
    float2(3.310000598e+1, 8.501668000e-2), // 440 nm
    float2(3.025441244e+1, 1.244618400e-1), // 450 nm
    float2(2.770814498e+1, 1.971720600e-1), // 460 nm
    float2(2.542420293e+1, 2.646157600e-1), // 470 nm
    float2(2.337081344e+1, 4.165924800e-1), // 480 nm
    float2(2.152060409e+1, 4.845198400e-1), // 490 nm
    float2(1.984992000e+1, 7.953520000e-1), // 500 nm
    float2(1.833825780e+1, 8.609148000e-1), // 510 nm
    float2(1.696779481e+1, 1.149498600e+0), // 520 nm
    float2(1.572299585e+1, 1.480537000e+0), // 530 nm
    float2(1.459028378e+1, 1.661103400e+0), // 540 nm
    float2(1.355776245e+1, 1.880900000e+0), // 550 nm
    float2(1.261498301e+1, 2.292548400e+0), // 560 nm
    float2(1.175274614e+1, 2.510732800e+0), // 570 nm
    float2(1.096293411e+1, 2.363485200e+0), // 580 nm
    float2(1.023836791e+1, 2.526317400e+0), // 590 nm
    float2(9.572685185e+0, 2.697210600e+0), // 600 nm
    float2(8.960235785e+0, 2.313507000e+0), // 610 nm
    float2(8.395992078e+0, 2.009876000e+0), // 620 nm
    float2(7.875471792e+0, 1.727741000e+0), // 630 nm
    float2(7.394671440e+0, 1.430558800e+0), // 640 nm
    float2(6.950008753e+0, 1.202701200e+0), // 650 nm
    float2(6.538272785e+0, 9.952648000e-1), // 660 nm
    float2(6.156580569e+0, 7.915902000e-1), // 670 nm
    float2(5.802339382e+0, 6.497166000e-1), // 680 nm
    float2(5.473213824e+0, 5.063920200e-1), // 690 nm
    float2(5.167097043e+0, 4.006317000e-1), // 700 nm
    float2(4.882085526e+0, 3.528568400e-1), // 710 nm
    float2(4.616456976e+0, 2.743427000e-1), // 720 nm
    float2(4.368650861e+0, 2.230210000e-1), // 730 nm
    float2(4.137251282e+0, 2.272127200e-1), // 740 nm
    float2(3.920971852e+0, 1.739563800e-1), // 750 nm
    float2(3.718642333e+0, 1.317167400e-1), // 760 nm
    float2(3.529196805e+0, 1.505257400e-1), // 770 nm
    float2(3.351663172e+0, 1.361771600e-1), // 780 nm
    float2(3.185153838e+0, 8.727376000e-2), // 790 nm
    float2(3.028857422e+0, 7.872910000e-2), // 800 nm
    float2(2.882031363e+0, 1.116717200e-1), // 810 nm
    float2(2.743995334e+0, 7.432242000e-2), // 820 nm
    float2(2.614125350e+0, 3.818227000e-2) // 830 nm
};
static const float3 kSolarSpectralWeight[48] =
{
    float3(4.978887923e-6, -4.119665446e-6, 2.858036961e-5), // 360 nm
    float3(1.752150070e-5, -1.468649417e-5, 1.024833365e-4), // 370 nm
    float3(5.476739652e-5, -4.655721135e-5, 3.258981395e-4), // 380 nm
    float3(1.846747969e-4, -1.579012896e-4, 1.107770569e-3), // 390 nm
    float3(9.352762855e-4, -8.069709443e-4, 5.676742123e-3), // 400 nm
    float3(3.095476870e-3, -2.707568745e-3, 1.918199601e-2), // 410 nm
    float3(9.505294173e-3, -8.478001474e-3, 6.097074434e-2), // 420 nm
    float3(1.734718057e-2, -1.605896663e-2, 1.213325168e-1), // 430 nm
    float3(2.206797766e-2, -2.200626137e-2, 1.848516770e-1), // 440 nm
    float3(1.634900129e-2, -2.002831884e-2, 2.087773882e-1), // 450 nm
    float3(2.001899814e-3, -1.113821880e-2, 1.972929992e-1), // 460 nm
    float3(-1.617361002e-2, 3.784973161e-3, 1.472148334e-1), // 470 nm
    float3(-3.392075094e-2, 2.213991705e-2, 9.180719598e-2), // 480 nm
    float3(-4.614719913e-2, 3.896731946e-2, 4.647952414e-2), // 490 nm
    float3(-6.380081140e-2, 6.336450611e-2, 2.297964276e-2), // 500 nm
    float3(-8.388982909e-2, 9.598585043e-2, 6.649499420e-3), // 510 nm
    float3(-9.180900279e-2, 1.262858344e-1, -5.815260398e-3), // 520 nm
    float3(-8.256045277e-2, 1.485823836e-1, -1.244872131e-2), // 530 nm
    float3(-5.293660258e-2, 1.490513640e-1, -1.552224862e-2), // 540 nm
    float3(-1.272398047e-2, 1.424056271e-1, -1.671076236e-2), // 550 nm
    float3(3.740351465e-2, 1.220902895e-1, -1.569889706e-2), // 560 nm
    float3(9.167846895e-2, 9.545154084e-2, -1.364612103e-2), // 570 nm
    float3(1.479270185e-1, 6.742489911e-2, -1.131634789e-2), // 580 nm
    float3(1.814966691e-1, 3.569282245e-2, -8.076179146e-3), // 590 nm
    float3(2.106305182e-1, 1.313335815e-2, -5.862413790e-3), // 600 nm
    float3(2.100046040e-1, -2.385099893e-3, -3.942976782e-3), // 610 nm
    float3(1.812659346e-1, -9.409986750e-3, -2.490151053e-3), // 620 nm
    float3(1.320311026e-1, -9.889417986e-3, -1.440690224e-3), // 630 nm
    float3(9.369992677e-2, -8.379881156e-3, -8.527859340e-4), // 640 nm
    float3(5.714472957e-2, -5.606399690e-3, -4.588699705e-4), // 650 nm
    float3(3.346113628e-2, -3.444814768e-3, -2.483572131e-4), // 660 nm
    float3(1.823082158e-2, -1.921125726e-3, -1.297567845e-4), // 670 nm
    float3(9.296388426e-3, -9.953765761e-4, -6.419025152e-5), // 680 nm
    float3(4.022663077e-3, -4.353414112e-4, -2.719475393e-5), // 690 nm
    float3(2.068116212e-3, -2.245471655e-4, -1.388948568e-5), // 700 nm
    float3(1.094561423e-3, -1.188427276e-4, -7.351089290e-6), // 710 nm
    float3(4.541157974e-4, -4.930593039e-5, -3.049846755e-6), // 720 nm
    float3(2.558597186e-4, -2.778012660e-5, -1.718358692e-6), // 730 nm
    float3(1.317418663e-4, -1.430396263e-5, -8.847798112e-7), // 740 nm
    float3(5.372786019e-5, -5.833539239e-6, -3.608368556e-7), // 750 nm
    float3(1.960877313e-5, -2.129034625e-6, -1.316928899e-7), // 760 nm
    float3(1.411054622e-5, -1.532062031e-6, -9.476659644e-8), // 770 nm
    float3(6.689351466e-6, -7.263007070e-7, -4.492577916e-8), // 780 nm
    float3(3.380021046e-6, -3.669878753e-7, -2.270028409e-8), // 790 nm
    float3(1.549953593e-6, -1.682872321e-7, -1.040950930e-8), // 800 nm
    float3(6.718717229e-7, -7.294892255e-8, -4.512298603e-9), // 810 nm
    float3(3.683960251e-7, -3.999883941e-8, -2.474152891e-9), // 820 nm
    float3(1.918554161e-7, -2.083082154e-8, -1.288504399e-9) // 830 nm
};

// Columns are effective density integrals in Mm, with authored density scales
// already applied. The grey aerosol term retains the existing Mie SSA/scale.
float3 AtmosphereSpectralSolarTransmission(float3 columns, float mieExtinction)
{
    float3 rgb = 0.0.xxx;
    [unroll]
    for (uint i = 0u; i < 48u; ++i)
    {
        const float tau = dot(kSolarSpectralExtinction[i], columns.xz);
        rgb += kSolarSpectralWeight[i] * exp(-tau);
    }
    // Negative display-basis components can arise for very long optical paths.
    // Preserve the physically integrated color before one final nonnegative projection.
    return max(rgb * exp(-mieExtinction * columns.y), 0.0.xxx);
}
#endif
