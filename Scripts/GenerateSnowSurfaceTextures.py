"""Generate periodic, physically sized SnowSurface material maps.
Requires numpy and Pillow. UV repeat = 0.512 m with 0.5 mm texels.
The noise is a deterministic morphology proxy, not measured snow data.
"""
import argparse
from pathlib import Path
import json
import numpy as np
from PIL import Image

SIZE, TILE_M, SEED = 1024, 0.512, 20261225
def standardize(a):
    a = a - a.mean()
    return a / max(float(a.std()), 1e-9)
def periodic_band(rng, small_m, large_m):
    # Difference of Gaussians in frequency space yields a stationary periodic field.
    k = np.fft.fftfreq(SIZE, TILE_M / SIZE)
    k2 = k[:, None]**2 + k[None, :]**2
    f = np.fft.fft2(rng.standard_normal((SIZE, SIZE)))
    filt = np.exp(-2*np.pi**2*small_m**2*k2) - np.exp(-2*np.pi**2*large_m**2*k2)
    return standardize(np.fft.ifft2(f*filt).real)
def bounded(a):
    return standardize(np.tanh(a * .65))
def gradients(h):
    # d/du and d/dv in physical metres, including periodic boundary derivatives.
    step = TILE_M/SIZE
    return ((np.roll(h, -1, 1)-np.roll(h, 1, 1))/(2*step),
            (np.roll(h, -1, 0)-np.roll(h, 1, 0))/(2*step))
def quantize(a):
    return np.rint(np.clip(a, 0, 1)*255).astype(np.uint8)
def generate(output, relief_scale):
    output.mkdir(parents=True, exist_ok=True)
    rng = np.random.default_rng(SEED)
    broad = bounded(periodic_band(rng, .011, .038))
    middle = bounded(periodic_band(rng, .003, .010))
    grain = bounded(periodic_band(rng, .00055, .00145))
    # centimetre relief: ~1.0 mm RMS; granular relief ~0.14 mm RMS.
    h = relief_scale * (.0010*broad + .00028*middle + .00014*grain)
    gx, gy = gradients(h)
    # Normal RG is signed tangent-space surface gradient; the engine reconstructs Z.
    nx, ny = -gx, -gy
    nz = np.ones_like(nx)
    norm = np.sqrt(nx*nx+ny*ny+nz*nz)
    normal = np.stack((nx/norm, ny/norm, nz/norm), axis=-1)
    encoded = quantize(normal*.5+.5)
    Image.fromarray(encoded, 'RGB').save(output/'T_SnowMicroNormal.png', optimize=True)
    # The high mean roughness represents unresolved ice microfacet variance.
    # Maps multiply the StandardLit roughness scalar .86.
    roughness = np.clip(.92 + .035*broad + .020*middle + .018*grain, .79, 1.0)
    Image.fromarray(quantize(roughness),'L').save(output/'T_SnowRoughness.png', optimize=True)
    stats = dict(tile_m=TILE_M, resolution=SIZE, seed=SEED, texel_mm=1000*TILE_M/SIZE,
                 relief_scale=relief_scale, height_rms_mm=float(h.std()*1000),
                 slope_rms=float(np.sqrt(np.mean(gx*gx+gy*gy))),
                 slope_percentile_95_deg=float(np.degrees(np.arctan(np.percentile(np.sqrt(gx*gx+gy*gy),95)))),
                 normal_mean_z=float(normal[...,2].mean()),
                 roughness_min=float(.86*roughness.min()), roughness_mean=float(.86*roughness.mean()),
                 roughness_max=float(.86*roughness.max()),
                 encoding='linear normal RG in tangent UV basis, linear scalar roughness')
    print(json.dumps(stats,indent=2))
if __name__ == '__main__':
    parser=argparse.ArgumentParser()
    parser.add_argument('--output',type=Path,default=Path(__file__).resolve().parents[1]/'Engine/Res/Materials/Snow')
    parser.add_argument('--relief-scale',type=float,default=0.6)
    args=parser.parse_args()
    if not 0 < args.relief_scale <= 2: parser.error('relief-scale must be in (0,2]')
    generate(args.output,args.relief_scale)

