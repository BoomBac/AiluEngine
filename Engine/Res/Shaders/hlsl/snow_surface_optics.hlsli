#ifndef AILU_SNOW_SURFACE_OPTICS_HLSLI
#define AILU_SNOW_SURFACE_OPTICS_HLSLI

// GBuffer3.a: negative = legacy foliage; [0,1] = standard dielectric F0;
// [2,34] = snow optics with F0 scaled by 32 to retain FP16 precision.
// Tagged alpha is discrete material data, never interpolate across pixels.
// Snow GBuffer1.a is perceptual roughness (sqrt of direct GGX alpha); all other encodings unchanged.
#if defined(AL_SNOW_OPTICS) && !defined(AL_SNOW_GLINT)
bool IsSnowSurfaceEncoding(float encoded) { return encoded >= 2.0f && encoded <= 34.0f; }
float EncodeSnowSurfaceF0(float f0) { return 2.0f + 32.0f * saturate(f0); }
float DecodeSurfaceF0(float encoded) { return IsSnowSurfaceEncoding(encoded) ? (encoded - 2.0f) * (1.0f / 32.0f) : encoded; }

#else
// V3 stores two independently normalized lobes; 64..127.9375 is exactly 1024 FP16 codes.
// Five bits ice F0 (0..0.062), five bits selected polished projected area (0..0.5).
bool IsSnowTextureCrystalEncoding(float encoded) { return encoded >= 128.0f && encoded < 2048.0f; }
bool IsSnowCrystalEncoding(float encoded) { return encoded >= 64.0f && encoded < 2048.0f; }
// Exactly 4096 positive normal FP16 patterns 0x5800..0x67ff.
// Same 5-bit F0 as V3; seven bits projected area (0..0.5).
float EncodeSnowTextureCrystal(float f0, float area) {
    uint code = (uint)round(saturate(f0 / 0.062f) * 31.0f) * 128u
              + (uint)round(saturate(area * 2.0f) * 127.0f);
    return f16tof32(0x5800u + code);
}
uint DecodeSnowTextureCrystalCode(float encoded) { return f32tof16(encoded) - 0x5800u; }
bool IsSnowSurfaceEncoding(float encoded) { return (encoded >= 2.0f && encoded <= 34.0f) || IsSnowCrystalEncoding(encoded); }
float EncodeSnowCrystal(float f0, float area) {
    uint code = (uint)round(saturate(f0 / 0.062f) * 31.0f) * 32u + (uint)round(saturate(area * 2.0f) * 31.0f);
    return 64.0f + float(code) * (1.0f / 16.0f);
}
uint DecodeSnowCrystalCode(float encoded) { return (uint)round((encoded - 64.0f) * 16.0f); }
float DecodeSnowCrystalArea(float encoded) { return IsSnowTextureCrystalEncoding(encoded) ? float(DecodeSnowTextureCrystalCode(encoded) & 127u) * (0.5f / 127.0f) : (IsSnowCrystalEncoding(encoded) ? float(DecodeSnowCrystalCode(encoded) & 31u) * (0.5f / 31.0f) : 0.0f); }
static const float kSnowCrystalAlpha = 0.03f;
float EncodeSnowSurfaceF0(float f0) { return 2.0f + 32.0f * saturate(f0); }
float DecodeSurfaceF0(float encoded) { return IsSnowTextureCrystalEncoding(encoded) ? float(DecodeSnowTextureCrystalCode(encoded) >> 7u) * 0.002f : IsSnowCrystalEncoding(encoded) ? float(DecodeSnowCrystalCode(encoded) >> 5u) * 0.002f : (IsSnowSurfaceEncoding(encoded) ? (encoded - 2.0f) * (1.0f / 32.0f) : encoded); }

#endif
// Conservative isotropic Chandrasekhar H function, fitted to the physical
// 256-point quadrature solution (not image fitting). Max relative H error
// < 0.046%; diffuse hemisphere integral 0.999540..1.000222.
// Multiplying H(mu_i)*H(mu_o)/(4*(mu_i+mu_o)) replaces Lambert.
float SnowConservativeH(float mu)
{
    mu = saturate(mu);
    return 1.0f + mu * (1.42498759f - 0.42247797f * log(max(mu, 1e-6f))
        + mu * (0.82919829f + mu * (-0.50745754f + mu * 0.16172729f)));
}
#endif
