#ifndef AILU_FILMIC_BLENDER
#define AILU_FILMIC_BLENDER
// Blender 5.0.1 / OCIO 2.4.2 Filmic, sRGB display, None look. Fixed LUT provenance/license: Textures/Filmic/README.md.
Texture2D<float4> _FilmicDesat;
Texture2D<float> _FilmicCurve;

float3 FilmicLattice(int3 rgb_index)
{
    rgb_index = clamp(rgb_index, 0, 32);
    // OCIO GPU data uses B-fast order; flatten (B,G,R) into x=B+33*G, y=R without interpolation.
    return _FilmicDesat.Load(int3(rgb_index.b + 33 * rgb_index.g, rgb_index.r, 0)).rgb;
}

float FilmicCurve(float value)
{
    const float position = saturate(value) * 4095.0;
    const float row = floor(position / 4095.0);
    const float2 uv = float2((position - row * 4095.0 + 0.5) / 4096.0, (row + 0.5) / 2.0);
    return _FilmicCurve.SampleLevel(g_LinearClampSampler, uv, 0);
}

float3 BlenderFilmicDisplay(float3 scene_linear)
{
    // Match OCIO's float32 log shaper. Source RGB remains scene-linear Rec.709 until this point.
    const float3 shaped = saturate(log2(max(scene_linear, 1.17549435e-38)) * 0.0399999991 + 0.498957247) * 32.0;
    const int3 base = (int3)floor(shaped);
    const float3 fraction = shaped - base;
    // Sort fractional axes to select one of six tetrahedra, retaining exact four-point interpolation.
    int first, second, third;
    if (fraction.r >= fraction.g)
    {
        if (fraction.g >= fraction.b) { first = 0; second = 1; third = 2; }
        else if (fraction.r >= fraction.b) { first = 0; second = 2; third = 1; }
        else { first = 2; second = 0; third = 1; }
    }
    else
    {
        if (fraction.g <= fraction.b) { first = 2; second = 1; third = 0; }
        else if (fraction.r >= fraction.b) { first = 1; second = 0; third = 2; }
        else { first = 1; second = 2; third = 0; }
    }
    int3 axis0 = 0, axis1 = 0;
    axis0[first] = 1;
    axis1[second] = 1;
    const float3 desaturated = FilmicLattice(base) * (1.0 - fraction[first]) +
        FilmicLattice(base + axis0) * (fraction[first] - fraction[second]) +
        FilmicLattice(base + axis0 + axis1) * (fraction[second] - fraction[third]) + FilmicLattice(base + 1) * fraction[third];
    const float3 curve_input = desaturated * 1.5151515;
    // OCIO's display transform returns encoded sRGB; caller removes this curve before the existing output encoding.
    return float3(FilmicCurve(curve_input.r), FilmicCurve(curve_input.g), FilmicCurve(curve_input.b));
}
#endif
