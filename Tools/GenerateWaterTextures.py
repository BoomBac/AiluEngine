#!/usr/bin/env python3
"""Generate the deterministic M2 water placeholder textures (512x512, seamless).

Outputs (linear data space, 8-bit PNG):
  T_Water_Detail_N.png  tangent-space detail normal map.
                        R/G = encoded tangent normal xy (n.xy * 0.5 + 0.5),
                        B   = encoded reconstructed z, A = 255.
                        Decodes with common.hlsli UnpackTangentNormal().
  T_Water_Foam.png      grayscale foam/lace mask replicated to RGB (shader reads .r).
                        High = dense foam, mid/low = lace + bubble holes, 0 = no foam.
  T_Water_Caustics.png  near-neutral RGB caustic light network with subtle dispersion.
                        Bright thin focused lines over a dark background.

Contract: Doc/exec-plans/active/AiluEngine_Water_Surface_Quality_ExecPlan.md (M2.1/M2.3/M2.4/M2.5).

Dependencies:
  Python 3.10+, numpy, Pillow (PIL).

Usage (runnable from the repo root or any working directory):
  python Tools/GenerateWaterTextures.py
  python Tools/GenerateWaterTextures.py --output-dir F:/AiluEngine/TestArtifacts/water-textures
  python Tools/GenerateWaterTextures.py --only foam --validation-report validation.json

Notes:
  - Synthesis is fully periodic (integer-cycle FFT spectral fields, toroidal Worley
    lookups, wrapped bilinear sampling) so both axes tile without seams.
  - Deterministic: fixed seeds derived from --seed; identical input -> identical bytes
    for a given numpy/Pillow version.
  - The script only writes the PNG files. Creating .alasset metadata and registering the
    assets in Engine/Res/assetdb.alasset is a separate integration step.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import math
import sys
from pathlib import Path
from typing import Callable

import numpy as np
from PIL import Image

REPO_ROOT = Path(__file__).resolve().parents[1]
DEFAULT_OUTPUT_DIR = REPO_ROOT / "Engine" / "Res" / "Textures" / "Water"
DEFAULT_SIZE = 512
DEFAULT_SEED = 20261220
MAX_ENCODED_XY = 0.94  # keep encoded xy magnitude safely below 1 after 8-bit quantization

TEXTURE_FILES = {
    "normal": "T_Water_Detail_N.png",
    "foam": "T_Water_Foam.png",
    "caustics": "T_Water_Caustics.png",
}


# ---------------------------------------------------------------------------
# Shared periodic synthesis helpers
# ---------------------------------------------------------------------------


def _rng(seed: int, salt: int) -> np.random.Generator:
    """Create a reproducible generator from the base seed and a feature salt."""
    return np.random.default_rng([seed, salt])


def _uv_grid(size: int) -> tuple[np.ndarray, np.ndarray]:
    """Pixel-center UV grid in [0, 1), x right and y down."""
    axis = (np.arange(size, dtype=np.float64) + 0.5) / size
    u, v = np.meshgrid(axis, axis)
    return u, v


def _smoothstep(edge0: float, edge1: float, x: np.ndarray) -> np.ndarray:
    """GLSL-style smoothstep; also accepts edge0 > edge1 for a reversed ramp."""
    t = np.clip((x - edge0) / (edge1 - edge0), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def _uniformize(field: np.ndarray) -> np.ndarray:
    """Rank-normalize a field to an exact uniform distribution in (0, 1)."""
    flat = field.ravel()
    order = np.argsort(flat, kind="stable")
    ranks = np.empty_like(order)
    ranks[order] = np.arange(flat.size)
    return (ranks.reshape(field.shape) + 0.5) / flat.size


def _wave_numbers(size: int) -> tuple[np.ndarray, np.ndarray, np.ndarray, np.ndarray]:
    """Integer wave numbers (cycles per tile) on the FFT lattice."""
    freq = np.fft.fftfreq(size, d=1.0 / size)
    kx, ky = np.meshgrid(freq, freq)
    k = np.hypot(kx, ky)
    theta = np.arctan2(ky, kx)
    return kx, ky, k, theta


def _random_phase_spectrum(size: int, rng: np.random.Generator) -> np.ndarray:
    """Hermitian unit-magnitude random-phase spectrum (real output guaranteed)."""
    noise = rng.standard_normal((size, size))
    spec = np.fft.fft2(noise)
    spec = spec / np.maximum(np.abs(spec), 1e-12)
    spec[0, 0] = 0.0
    return spec


def _log_bands(k: np.ndarray, bands: list[tuple[float, float, float]]) -> np.ndarray:
    """Sum of log-normal radial envelopes: (center cycles/tile, sigma_logk, weight)."""
    log_k = np.log(np.maximum(k, 1e-9))
    amp = np.zeros_like(k)
    for center, sigma, weight in bands:
        amp += weight * np.exp(-0.5 * ((log_k - math.log(center)) / sigma) ** 2)
    return amp


def _spectral_noise(
    size: int,
    rng: np.random.Generator,
    bands: list[tuple[float, float, float]],
) -> np.ndarray:
    """Zero-mean periodic scalar noise synthesized on the FFT lattice."""
    _, _, k, _ = _wave_numbers(size)
    amp = _log_bands(k, bands)
    amp[0, 0] = 0.0
    field = np.fft.ifft2(_random_phase_spectrum(size, rng) * amp).real
    return field


def _sample_periodic(field: np.ndarray, u: np.ndarray, v: np.ndarray) -> np.ndarray:
    """Bilinear lookup of a periodic square field at tile UV coordinates."""
    size = field.shape[0]
    x = np.mod(u, 1.0) * size - 0.5
    y = np.mod(v, 1.0) * size - 0.5
    x0 = np.floor(x).astype(np.int64)
    y0 = np.floor(y).astype(np.int64)
    tx = x - x0
    ty = y - y0
    x0 %= size
    y0 %= size
    x1 = (x0 + 1) % size
    y1 = (y0 + 1) % size
    return (
        (1.0 - tx) * (1.0 - ty) * field[y0, x0]
        + tx * (1.0 - ty) * field[y0, x1]
        + (1.0 - tx) * ty * field[y1, x0]
        + tx * ty * field[y1, x1]
    )


def _worley_tileable(
    size: int,
    cells: int,
    rng: np.random.Generator,
    jitter: float = 0.9,
    warp: tuple[np.ndarray, np.ndarray] | None = None,
    warp_strength: float = 0.0,
) -> tuple[np.ndarray, np.ndarray, np.ndarray, np.ndarray]:
    """Toroidal Worley/Voronoi lookup on a jittered cells x cells periodic grid.

    Returns (f1, f2, f3, nearest_cell_id) in cell units. `warp` is an optional pair of
    periodic scalar fields; `warp_strength` is in tile units. Warping preserves tiling.
    """
    u, v = _uv_grid(size)
    if warp is not None:
        u = u + warp_strength * warp[0]
        v = v + warp_strength * warp[1]
    px = np.mod(u, 1.0) * cells
    py = np.mod(v, 1.0) * cells
    ix = np.floor(px).astype(np.int64)
    iy = np.floor(py).astype(np.int64)
    fx = px - ix
    fy = py - iy
    offset_x = 0.5 + (rng.random((cells, cells)) - 0.5) * jitter
    offset_y = 0.5 + (rng.random((cells, cells)) - 0.5) * jitter

    dists = []
    ids = []
    for dy in (-1, 0, 1):
        for dx in (-1, 0, 1):
            cx = (ix + dx) % cells
            cy = (iy + dy) % cells
            sx = dx + offset_x[cy, cx] - fx
            sy = dy + offset_y[cy, cx] - fy
            dists.append(sx * sx + sy * sy)
            ids.append(cy * cells + cx)
    dists = np.stack(dists, axis=-1)
    ids = np.stack(ids, axis=-1)
    order = np.argsort(dists, axis=-1)
    sorted_d = np.take_along_axis(dists, order, axis=-1)
    nearest_id = np.take_along_axis(ids, order[..., :1], axis=-1)[..., 0]
    d1 = np.sqrt(sorted_d[..., 0])
    d2 = np.sqrt(sorted_d[..., 1])
    d3 = np.sqrt(sorted_d[..., 2])
    return d1, d2, d3, nearest_id


def _periodic_vector_noise(
    size: int,
    rng: np.random.Generator,
    bands: list[tuple[float, float, float]],
) -> tuple[np.ndarray, np.ndarray]:
    """Unit-std pair of independent periodic scalar fields for domain warping."""
    fx = _spectral_noise(size, rng, bands)
    fy = _spectral_noise(size, rng, bands)
    return fx / max(float(np.std(fx)), 1e-9), fy / max(float(np.std(fy)), 1e-9)


# ---------------------------------------------------------------------------
# T_Water_Detail_N: tangent-space detail normal map
# ---------------------------------------------------------------------------


def GenerateNormalMap(size: int, seed: int) -> np.ndarray:
    """Synthesize a seamless multi-scale water ripple normal map as RGBA uint8."""
    kx, ky, k, theta = _wave_numbers(size)
    inv_k = np.zeros_like(k)
    np.divide(1.0, k, out=inv_k, where=k > 0.0)

    # Slope amplitude spectrum (cycles per tile): narrow, separated bands keep smooth
    # ripple trains (broad swell -> wind ripples -> fine capillary), with a gentle
    # low-pass rolloff well before Nyquist.
    bands = [
        (3.5, 0.22, 0.35),
        (7.5, 0.20, 1.00),
        (15.0, 0.20, 0.50),
        (32.0, 0.22, 0.20),
        (65.0, 0.24, 0.07),
    ]
    k_cut = 0.28 * size
    env = _log_bands(k, bands)
    env *= 1.0 / (1.0 + (k / k_cut) ** 8)
    env *= _smoothstep(1.0, 3.0, k)
    # Two broad, non-collinear wind fans (-20 deg and +54 deg) over a soft isotropic
    # base: crossing ripples without a single dominant stripe direction.
    lobe_a = np.cos(theta + 0.35)
    lobe_b = np.cos(theta - 0.95)
    direction = 0.18 + 0.50 * lobe_a**2 + 0.32 * lobe_b**4
    amp = env * direction
    amp[0, 0] = 0.0

    base = _random_phase_spectrum(size, _rng(seed + 92, 101)) * amp
    gx = np.fft.ifft2(base * (1j * kx * inv_k)).real  # d(height)/dx (image x right)
    gy = np.fft.ifft2(base * (1j * ky * inv_k)).real  # d(height)/dy (image y down)

    radius = np.hypot(gx, gy)
    # Normalize slope magnitude so the strongest ripples stay safely below |xy| = 1.
    scale = 0.95 / max(float(np.percentile(radius, 99.8)), 1e-9)
    sx = gx * scale
    sy = gy * scale
    inv_len = 1.0 / np.sqrt(1.0 + sx * sx + sy * sy)
    # OpenGL-style green-up tangent normal: nx = -dh/dx, ny = +dh/dy_image, nz = 1.
    nx = -sx * inv_len
    ny = sy * inv_len

    peak = float(np.max(np.hypot(nx, ny)))
    if peak > MAX_ENCODED_XY:
        clamp_scale = MAX_ENCODED_XY / peak
        nx *= clamp_scale
        ny *= clamp_scale

    r_u8 = np.rint((nx * 0.5 + 0.5) * 255.0).clip(0.0, 255.0).astype(np.uint8)
    g_u8 = np.rint((ny * 0.5 + 0.5) * 255.0).clip(0.0, 255.0).astype(np.uint8)

    # Reconstruct z from the quantized RG exactly as UnpackTangentNormal() does.
    ex = r_u8.astype(np.float64) / 255.0 * 2.0 - 1.0
    ey = g_u8.astype(np.float64) / 255.0 * 2.0 - 1.0
    norm_sq = ex * ex + ey * ey
    if float(norm_sq.max()) >= 1.0:
        # Defensive re-encode: shrink xy until every texel decodes to z > 0.
        shrink = math.sqrt(0.99 / float(norm_sq.max()))
        nx *= shrink
        ny *= shrink
        r_u8 = np.rint((nx * 0.5 + 0.5) * 255.0).clip(0.0, 255.0).astype(np.uint8)
        g_u8 = np.rint((ny * 0.5 + 0.5) * 255.0).clip(0.0, 255.0).astype(np.uint8)
        ex = r_u8.astype(np.float64) / 255.0 * 2.0 - 1.0
        ey = g_u8.astype(np.float64) / 255.0 * 2.0 - 1.0
        norm_sq = ex * ex + ey * ey
    ez = np.sqrt(np.maximum(0.0, 1.0 - norm_sq))
    b_u8 = np.rint((ez * 0.5 + 0.5) * 255.0).clip(0.0, 255.0).astype(np.uint8)
    a_u8 = np.full((size, size), 255, dtype=np.uint8)
    return np.stack([r_u8, g_u8, b_u8, a_u8], axis=-1)


# ---------------------------------------------------------------------------
# T_Water_Foam: seamless foam / lace mask
# ---------------------------------------------------------------------------


def _cell_wall(d1: np.ndarray, d2: np.ndarray, width: float) -> np.ndarray:
    """Soft Voronoi edge mask: 1 on cell walls, 0 inside cells (cell units)."""
    return _smoothstep(width, 0.0, d2 - d1)


def _bubble_ring(d1: np.ndarray, radius: float, width: float) -> np.ndarray:
    """Soft circular bubble rim around Voronoi cell centers (cell units)."""
    return _smoothstep(width, 0.0, np.abs(d1 - radius))


def GenerateFoamMask(size: int, seed: int) -> np.ndarray:
    """Synthesize a seamless foam mask (grayscale replicated to RGB uint8)."""
    u, v = _uv_grid(size)
    base = seed + 2

    # Low-frequency clump coverage with periodic domain warping for organic contours.
    warp_cov = _periodic_vector_noise(size, _rng(base, 201), [(1.5, 0.45, 1.0), (3.0, 0.40, 0.55)])
    macro_raw = _spectral_noise(
        size, _rng(base, 202), [(2.0, 0.45, 1.0), (3.8, 0.42, 0.62), (7.0, 0.38, 0.30)]
    )
    macro = _sample_periodic(macro_raw, u + 0.075 * warp_cov[0], v + 0.075 * warp_cov[1])
    macro01 = _uniformize(macro)

    breakup_raw = _spectral_noise(
        size, _rng(base, 203), [(6.0, 0.45, 1.0), (12.0, 0.42, 0.65), (22.0, 0.38, 0.35)]
    )
    breakup = _uniformize(
        _sample_periodic(breakup_raw, u + 0.04 * warp_cov[0], v + 0.04 * warp_cov[1])
    )
    breakup_fine = _uniformize(
        _spectral_noise(size, _rng(base, 204), [(9.0, 0.42, 1.0), (18.0, 0.40, 0.65)])
    )
    breakup_fine2 = _uniformize(
        _spectral_noise(size, _rng(base, 206), [(5.0, 0.42, 1.0), (11.0, 0.40, 0.60)])
    )

    # Shared periodic warp for toroidal Worley bubble cells. Each layer also gets a
    # per-cell random presence value so bubble holes/rings vary from cell to cell.
    warp_cells = _periodic_vector_noise(size, _rng(base, 205), [(2.0, 0.45, 1.0), (4.0, 0.40, 0.5)])
    layer_specs = [
        (11, 0.85, 0.018, 211),  # large foam clumps
        (22, 0.90, 0.012, 212),  # medium bubbles
        (44, 0.92, 0.008, 213),  # small bubbles
        (76, 0.92, 0.006, 214),  # fine bubble lace
    ]
    layers = []
    for cells, jitter, warp_strength, salt in layer_specs:
        d1, d2, _, cell_id = _worley_tileable(
            size,
            cells,
            _rng(base, salt),
            jitter=jitter,
            warp=warp_cells,
            warp_strength=warp_strength,
        )
        presence = _rng(base, salt + 100).uniform(0.0, 1.0, size=cells * cells)
        layers.append((d1, d2, cell_id, presence))
    (d1_a, d2_a, _, _), (d1_b, d2_b, cid_b, pres_b), (d1_c, d2_c, cid_c, pres_c), (d1_d, d2_d, cid_d, pres_d) = layers

    wall_a = _cell_wall(d1_a, d2_a, 0.12)
    wall_b = _cell_wall(d1_b, d2_b, 0.15)
    wall_c = _cell_wall(d1_c, d2_c, 0.18)
    wall_d = _cell_wall(d1_d, d2_d, 0.20)

    region = _smoothstep(0.40, 0.68, macro01)
    core = _smoothstep(0.58, 0.82, macro01)
    transition = region * (1.0 - core)

    # Dense foam: bright bubbly fill, brighter cell walls, per-cell darker bubble centers.
    hole_b = _smoothstep(0.26, 0.05, d1_b)
    hole_b *= (0.35 + 0.65 * pres_b[cid_b]) * _smoothstep(0.25, 0.55, breakup_fine2)
    hole_c = _smoothstep(0.24, 0.04, d1_c)
    hole_c *= (0.35 + 0.65 * pres_c[cid_c]) * _smoothstep(0.25, 0.60, breakup_fine)
    hole_d = _smoothstep(0.22, 0.04, d1_d)
    hole_d *= (0.30 + 0.70 * pres_d[cid_d]) * breakup
    dense = 0.74 + 0.18 * wall_b + 0.14 * wall_c + 0.10 * wall_d
    dense += 0.07 * _bubble_ring(d1_c, 0.36, 0.10)
    dense -= 0.24 * hole_b + 0.20 * hole_c + 0.12 * hole_d
    dense = np.clip(dense, 0.0, 1.0)

    # Lace transition: multi-scale cell walls + per-cell bubble rings, eroded into a
    # perforated web that fades to true zero outside the foam region.
    lace = 0.55 * wall_a + 0.82 * wall_b + 0.72 * wall_c + 0.46 * wall_d
    ring_b = _bubble_ring(d1_b, 0.36, 0.11) * _smoothstep(0.15, 0.55, pres_b[cid_b])
    ring_c = _bubble_ring(d1_c, 0.35, 0.13) * _smoothstep(0.15, 0.55, pres_c[cid_c])
    lace = np.maximum(lace, 0.85 * ring_b)
    lace = np.maximum(lace, 0.78 * ring_c)
    erosion = _smoothstep(0.32, 0.60, breakup)
    lace = np.clip(lace, 0.0, 1.0) * (0.20 + 0.80 * erosion)
    lace += 0.38 * wall_d * _smoothstep(0.55, 0.85, breakup_fine)
    lace = np.clip(lace, 0.0, 1.0)

    foam = core * dense + transition * lace
    foam *= _smoothstep(0.38, 0.46, macro01)
    foam = np.clip(foam, 0.0, 1.0)
    # Keep true zero outside foam regions and quantize.
    foam_u8 = np.rint(foam * 255.0).clip(0.0, 255.0).astype(np.uint8)
    return np.stack([foam_u8, foam_u8, foam_u8], axis=-1)


# ---------------------------------------------------------------------------
# T_Water_Caustics: seamless caustic light network
# ---------------------------------------------------------------------------


def _worley_caustic_web(
    size: int,
    cells: int,
    rng: np.random.Generator,
    jitter: float,
    warp: tuple[np.ndarray, np.ndarray],
    warp_strength: float,
    width_sharp: float,
    width_soft: float,
    soft_weight: float,
    vertex_width: float,
    vertex_gain: float,
    modulation: np.ndarray,
    mod_lo: float,
    mod_hi: float,
) -> np.ndarray:
    """Toroidal Worley cell web with sharp focused edges, soft halo and bright vertices."""
    d1, d2, d3, _ = _worley_tileable(
        size, cells, rng, jitter=jitter, warp=warp, warp_strength=warp_strength
    )
    edge = d2 - d1
    sharp = 1.0 / (1.0 + (edge / width_sharp) ** 2)
    soft = 1.0 / (1.0 + (edge / width_soft) ** 2)
    vertex = 1.0 / (1.0 + ((d3 - d1) / vertex_width) ** 2)
    web = (1.0 - soft_weight) * sharp + soft_weight * soft
    web *= (1.0 - vertex_gain) + vertex_gain * 1.7 * vertex
    web *= mod_lo + mod_hi * modulation
    return web


def _caustic_network(size: int, seed: int) -> np.ndarray:
    """Scalar periodic caustic network in 0..1 (bright focused ridges over dark cells)."""
    modulation = _uniformize(
        _spectral_noise(size, _rng(seed, 304), [(2.5, 0.40, 1.0), (5.0, 0.40, 0.55)])
    )

    # Primary and secondary toroidal Worley webs at different cell scales, each with its
    # own smooth periodic domain warp and complementary brightness modulation.
    warp_a = _periodic_vector_noise(size, _rng(seed, 302), [(2.0, 0.45, 1.0), (4.0, 0.40, 0.5)])
    web_primary = _worley_caustic_web(
        size,
        14,
        _rng(seed, 303),
        jitter=0.90,
        warp=warp_a,
        warp_strength=0.032,
        width_sharp=0.068,
        width_soft=0.185,
        soft_weight=0.44,
        vertex_width=0.15,
        vertex_gain=0.50,
        modulation=modulation,
        mod_lo=0.40,
        mod_hi=0.60,
    )
    warp_b = _periodic_vector_noise(size, _rng(seed, 312), [(3.0, 0.42, 1.0), (6.0, 0.40, 0.6)])
    web_secondary = _worley_caustic_web(
        size,
        28,
        _rng(seed, 313),
        jitter=0.92,
        warp=warp_b,
        warp_strength=0.0352,
        width_sharp=0.078,
        width_soft=0.2028,
        soft_weight=0.44,
        vertex_width=0.15,
        vertex_gain=0.50,
        modulation=(1.0 - modulation) * 0.85,
        mod_lo=0.40,
        mod_hi=0.60,
    )
    web = np.maximum(web_primary, 0.52 * web_secondary)

    # Periodic spectral interference gently modulates network brightness.
    interference = _uniformize(
        _spectral_noise(size, _rng(seed, 305), [(4.5, 0.38, 1.0), (8.0, 0.35, 0.60), (14.0, 0.35, 0.30)])
    )
    web *= 0.88 + 0.216 * interference
    return np.clip(web * 1.06 - 0.02, 0.0, 1.0) ** 0.93


def GenerateCausticsMap(size: int, seed: int) -> np.ndarray:
    """Synthesize a seamless near-neutral RGB caustic texture with subtle dispersion."""
    scalar = _caustic_network(size, seed + 9)
    u, v = _uv_grid(size)
    # Subtle lateral dispersion: blend a small periodic offset copy into R/B only.
    shift = 0.0035
    red_shift = _sample_periodic(scalar, u - shift, v - shift * 0.6)
    blue_shift = _sample_periodic(scalar, u + shift, v + shift * 0.6)
    red = 0.88 * scalar + 0.12 * red_shift
    green = scalar
    blue = 0.88 * scalar + 0.12 * blue_shift
    rgb = np.stack([red, green, blue], axis=-1)
    return np.rint(np.clip(rgb, 0.0, 1.0) * 255.0).astype(np.uint8)


# ---------------------------------------------------------------------------
# Validation
# ---------------------------------------------------------------------------


def _seam_stats(channel: np.ndarray, axis: int) -> dict[str, float]:
    """Compare wrap-edge neighbor difference with interior neighbor differences.

    `axis` is the pixel axis the wrap boundary crosses (1 = left/right x, 0 = top/bottom y).
    global = wrap_diff / mean(all interior adjacent-pair diffs);
    local  = wrap_diff / mean(adjacent interior pairs directly beside both edges).
    For a periodic stationary texture both ratios are ~1.0; a visible seam pushes the
    wrap difference far above the interior reference.
    """
    lines = np.moveaxis(channel, axis, 0)
    wrap = float(np.mean(np.abs(lines[0] - lines[-1])))
    inner = float(np.mean(np.abs(np.diff(lines, axis=0))))
    near = 0.5 * (
        float(np.mean(np.abs(lines[1] - lines[0])))
        + float(np.mean(np.abs(lines[-2] - lines[-1])))
    )
    return {"global": wrap / max(inner, 1e-9), "local": wrap / max(near, 1e-9)}


def _check_seams(metrics: dict, prefix: str, errors: list[str]) -> None:
    for axis in ("x", "y"):
        local = metrics[f"{prefix}_local_{axis}"]
        glob = metrics[f"{prefix}_global_{axis}"]
        if not (0.55 <= local <= 1.80):
            errors.append(f"{prefix} seam local ratio {axis}={local:.3f} outside [0.55, 1.80]")
        if not (0.45 <= glob <= 2.00):
            errors.append(f"{prefix} seam global ratio {axis}={glob:.3f} outside [0.45, 2.00]")


def _stats(values: np.ndarray) -> dict[str, float]:
    v = values.astype(np.float64)
    return {
        "min": float(v.min()),
        "max": float(v.max()),
        "mean": float(v.mean()),
        "std": float(v.std()),
        "p01": float(np.percentile(v, 1)),
        "p05": float(np.percentile(v, 5)),
        "p50": float(np.percentile(v, 50)),
        "p95": float(np.percentile(v, 95)),
        "p99": float(np.percentile(v, 99)),
    }


def _load_image(path: Path, expected_mode: str, expected_size: int, errors: list[str]) -> np.ndarray:
    with Image.open(path) as image:
        image.load()
        if image.size != (expected_size, expected_size):
            errors.append(f"unexpected size {image.size}, expected ({expected_size}, {expected_size})")
        if image.mode != expected_mode:
            errors.append(f"unexpected mode {image.mode}, expected {expected_mode}")
        array = np.asarray(image)
    if array.dtype != np.uint8:
        errors.append(f"unexpected dtype {array.dtype}, expected uint8")
    return array


def _validate_normal(path: Path, expected_size: int) -> tuple[dict, list[str]]:
    errors: list[str] = []
    rgba = _load_image(path, "RGBA", expected_size, errors)
    r = rgba[..., 0].astype(np.float64) / 255.0 * 2.0 - 1.0
    g = rgba[..., 1].astype(np.float64) / 255.0 * 2.0 - 1.0
    b = rgba[..., 2].astype(np.float64) / 255.0 * 2.0 - 1.0
    a = rgba[..., 3]
    norm_sq = r * r + g * g
    max_norm_sq = float(norm_sq.max())
    z_decoded = np.sqrt(np.maximum(0.0, 1.0 - norm_sq))
    min_z = float(z_decoded.min())
    b_error = float(np.max(np.abs(b - z_decoded)))
    tilt_deg = np.degrees(np.arccos(np.clip(z_decoded, 0.0, 1.0)))
    seam_x = _seam_stats(rgba[..., :2].astype(np.float64), 1)
    seam_y = _seam_stats(rgba[..., :2].astype(np.float64), 0)
    metrics = {
        "file": path.name,
        "size": [int(rgba.shape[1]), int(rgba.shape[0])],
        "mode": "RGBA",
        "bytes": path.stat().st_size,
        "sha256": hashlib.sha256(path.read_bytes()).hexdigest(),
        "max_encoded_xy_norm": math.sqrt(max_norm_sq),
        "max_encoded_xy_norm_sq": max_norm_sq,
        "min_decoded_z": min_z,
        "rms_encoded_xy": float(np.sqrt(np.mean(norm_sq))),
        "mean_tilt_deg": float(tilt_deg.mean()),
        "p99_tilt_deg": float(np.percentile(tilt_deg, 99)),
        "b_channel_max_abs_error": b_error,
        "alpha_min": int(a.min()),
        "alpha_max": int(a.max()),
        "seam_local_x": seam_x["local"],
        "seam_local_y": seam_y["local"],
        "seam_global_x": seam_x["global"],
        "seam_global_y": seam_y["global"],
        "channel_stats": {
            "r": _stats(rgba[..., 0]),
            "g": _stats(rgba[..., 1]),
            "b": _stats(rgba[..., 2]),
        },
    }
    if max_norm_sq >= 1.0:
        errors.append(f"encoded xy norm squared {max_norm_sq:.6f} >= 1")
    if min_z <= 0.0:
        errors.append(f"decoded z minimum {min_z:.6f} <= 0")
    if b_error > 1.5 / 255.0:
        errors.append(f"B channel does not match reconstructed z (max err {b_error:.5f})")
    if int(a.min()) != 255 or int(a.max()) != 255:
        errors.append("alpha channel is not fully opaque")
    if metrics["rms_encoded_xy"] < 0.12:
        errors.append(f"normal map is too flat (rms xy {metrics['rms_encoded_xy']:.4f})")
    _check_seams(metrics, "seam", errors)
    return metrics, errors


def _validate_foam(path: Path, expected_size: int) -> tuple[dict, list[str]]:
    errors: list[str] = []
    rgb = _load_image(path, "RGB", expected_size, errors)
    channel = rgb[..., 0].astype(np.float64) / 255.0
    seam_x = _seam_stats(rgb[..., 0].astype(np.float64), 1)
    seam_y = _seam_stats(rgb[..., 0].astype(np.float64), 0)
    stats = _stats(channel)
    metrics = {
        "file": path.name,
        "size": [int(rgb.shape[1]), int(rgb.shape[0])],
        "mode": "RGB",
        "bytes": path.stat().st_size,
        "sha256": hashlib.sha256(path.read_bytes()).hexdigest(),
        "grayscale_replicated": bool(
            np.array_equal(rgb[..., 0], rgb[..., 1]) and np.array_equal(rgb[..., 0], rgb[..., 2])
        ),
        "mean": stats["mean"],
        "std": stats["std"],
        "min": stats["min"],
        "max": stats["max"],
        "p01": stats["p01"],
        "p05": stats["p05"],
        "p50": stats["p50"],
        "p95": stats["p95"],
        "p99": stats["p99"],
        "fraction_zero": float(np.mean(channel <= 2.0 / 255.0)),
        "fraction_bright": float(np.mean(channel >= 0.80)),
        "fraction_lace_mid": float(np.mean((channel > 0.08) & (channel < 0.65))),
        "seam_local_x": seam_x["local"],
        "seam_local_y": seam_y["local"],
        "seam_global_x": seam_x["global"],
        "seam_global_y": seam_y["global"],
    }
    if not metrics["grayscale_replicated"]:
        errors.append("foam channels are not replicated grayscale")
    if stats["std"] < 0.20:
        errors.append(f"foam contrast too low (std {stats['std']:.4f})")
    if stats["max"] < 0.90:
        errors.append(f"foam peak too low (max {stats['max']:.4f})")
    if metrics["fraction_zero"] < 0.05:
        errors.append(f"foam has too little true zero area ({metrics['fraction_zero']:.3f})")
    if metrics["fraction_bright"] < 0.05:
        errors.append(f"foam dense area too small ({metrics['fraction_bright']:.3f})")
    if metrics["fraction_lace_mid"] < 0.05:
        errors.append(f"foam lace transition too small ({metrics['fraction_lace_mid']:.3f})")
    if not (0.12 <= stats["mean"] <= 0.65):
        errors.append(f"foam mean {stats['mean']:.4f} outside [0.12, 0.65]")
    _check_seams(metrics, "seam", errors)
    return metrics, errors


def _validate_caustics(path: Path, expected_size: int) -> tuple[dict, list[str]]:
    errors: list[str] = []
    rgb = _load_image(path, "RGB", expected_size, errors)
    channel = rgb[..., 0].astype(np.float64) / 255.0
    seam_x = _seam_stats(rgb[..., 0].astype(np.float64), 1)
    seam_y = _seam_stats(rgb[..., 0].astype(np.float64), 0)
    stats = _stats(channel)
    channel_means = [float(rgb[..., c].astype(np.float64).mean() / 255.0) for c in range(3)]
    channel_std = [float(rgb[..., c].astype(np.float64).std() / 255.0) for c in range(3)]
    metrics = {
        "file": path.name,
        "size": [int(rgb.shape[1]), int(rgb.shape[0])],
        "mode": "RGB",
        "bytes": path.stat().st_size,
        "sha256": hashlib.sha256(path.read_bytes()).hexdigest(),
        "mean": stats["mean"],
        "std": stats["std"],
        "min": stats["min"],
        "max": stats["max"],
        "p01": stats["p01"],
        "p05": stats["p05"],
        "p50": stats["p50"],
        "p95": stats["p95"],
        "p99": stats["p99"],
        "fraction_dark": float(np.mean(channel <= 0.05)),
        "fraction_bright": float(np.mean(channel >= 0.80)),
        "channel_means": channel_means,
        "channel_stds": channel_std,
        "channel_mean_spread": max(channel_means) - min(channel_means),
        "seam_local_x": seam_x["local"],
        "seam_local_y": seam_y["local"],
        "seam_global_x": seam_x["global"],
        "seam_global_y": seam_y["global"],
    }
    if stats["std"] < 0.12:
        errors.append(f"caustics contrast too low (std {stats['std']:.4f})")
    if stats["max"] < 0.90:
        errors.append(f"caustics peak too low (max {stats['max']:.4f})")
    if metrics["fraction_dark"] < 0.10:
        errors.append(f"caustics dark background too small ({metrics['fraction_dark']:.3f})")
    if metrics["fraction_bright"] < 0.008:
        errors.append(f"caustics bright ridges too sparse ({metrics['fraction_bright']:.3f})")
    if not (0.08 <= stats["mean"] <= 0.40):
        errors.append(f"caustics mean {stats['mean']:.4f} outside [0.08, 0.40]")
    if metrics["channel_mean_spread"] > 0.01:
        errors.append(f"caustics channel mean spread too large ({metrics['channel_mean_spread']:.5f})")
    _check_seams(metrics, "seam", errors)
    return metrics, errors


def ValidateOutputs(
    output_dir: Path,
    expected_size: int = DEFAULT_SIZE,
    keys: list[str] | None = None,
) -> tuple[dict, list[str]]:
    validators = {
        "normal": _validate_normal,
        "foam": _validate_foam,
        "caustics": _validate_caustics,
    }
    summary: dict = {"textures": {}, "passed": True, "errors": []}
    for key, filename in TEXTURE_FILES.items():
        if keys is not None and key not in keys:
            continue
        path = output_dir / filename
        if not path.is_file():
            summary["textures"][key] = {"file": filename, "missing": True}
            summary["passed"] = False
            summary["errors"].append(f"{filename}: missing")
            continue
        metrics, errors = validators[key](path, expected_size)
        summary["textures"][key] = metrics
        if errors:
            summary["passed"] = False
            for error in errors:
                summary["errors"].append(f"{filename}: {error}")
    return summary, summary["errors"]


# ---------------------------------------------------------------------------
# CLI
# ---------------------------------------------------------------------------


def _print_validation(summary: dict) -> None:
    print("\nValidation summary")
    print("==================")
    for key in ("normal", "foam", "caustics"):
        if key not in summary["textures"]:
            continue
        m = summary["textures"][key]
        if m.get("missing"):
            print(f"[{key}] MISSING")
            continue
        seam = (
            f"seam_local=({m['seam_local_x']:.3f},{m['seam_local_y']:.3f}) "
            f"seam_global=({m['seam_global_x']:.3f},{m['seam_global_y']:.3f})"
        )
        if key == "normal":
            print(
                f"[normal] {m['file']} {m['size'][0]}x{m['size'][1]} {m['mode']} "
                f"max|xy|={m['max_encoded_xy_norm']:.4f} min_z={m['min_decoded_z']:.4f} "
                f"rms|xy|={m['rms_encoded_xy']:.4f} mean_tilt={m['mean_tilt_deg']:.2f}deg "
                f"p99_tilt={m['p99_tilt_deg']:.2f}deg B_err={m['b_channel_max_abs_error']:.5f} {seam}"
            )
        elif key == "foam":
            print(
                f"[foam]   {m['file']} {m['size'][0]}x{m['size'][1]} {m['mode']} "
                f"min={m['min']:.3f} max={m['max']:.3f} mean={m['mean']:.3f} std={m['std']:.3f} "
                f"zero={m['fraction_zero']:.3f} mid={m['fraction_lace_mid']:.3f} "
                f"bright={m['fraction_bright']:.3f} {seam}"
            )
        else:
            print(
                f"[caustics] {m['file']} {m['size'][0]}x{m['size'][1]} {m['mode']} "
                f"min={m['min']:.3f} max={m['max']:.3f} mean={m['mean']:.3f} std={m['std']:.3f} "
                f"dark={m['fraction_dark']:.3f} bright={m['fraction_bright']:.3f} "
                f"ch_mean_spread={m['channel_mean_spread']:.5f} {seam}"
            )
    if summary["passed"]:
        print("RESULT: PASS")
    else:
        print("RESULT: FAIL")
        for error in summary["errors"]:
            print(f"  - {error}")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument(
        "--output-dir",
        type=Path,
        default=DEFAULT_OUTPUT_DIR,
        help=f"Output directory (default: {DEFAULT_OUTPUT_DIR})",
    )
    parser.add_argument("--size", type=int, default=DEFAULT_SIZE, help="Texture size (default: 512)")
    parser.add_argument("--seed", type=int, default=DEFAULT_SEED, help="Base seed (default: 20261220)")
    parser.add_argument(
        "--only",
        choices=("normal", "foam", "caustics"),
        action="append",
        default=None,
        help="Generate only the selected texture(s); default generates all three",
    )
    parser.add_argument(
        "--no-validate",
        action="store_true",
        help="Skip post-generation validation",
    )
    parser.add_argument(
        "--validation-report",
        type=Path,
        default=None,
        help="Optional path to write the validation summary as JSON",
    )
    args = parser.parse_args(argv)

    if args.size < 64 or args.size > 4096:
        parser.error("--size must be in [64, 4096]")
    output_dir = args.output_dir.resolve()
    output_dir.mkdir(parents=True, exist_ok=True)
    selected = args.only if args.only else ["normal", "foam", "caustics"]

    generators: dict[str, Callable[[int, int], np.ndarray]] = {
        "normal": GenerateNormalMap,
        "foam": GenerateFoamMask,
        "caustics": GenerateCausticsMap,
    }
    for key in selected:
        image = generators[key](args.size, args.seed)
        path = output_dir / TEXTURE_FILES[key]
        Image.fromarray(image).save(path, format="PNG", optimize=True)
        print(f"Wrote {path} ({path.stat().st_size} bytes)")

    if args.no_validate:
        return 0
    summary, errors = ValidateOutputs(output_dir, args.size, selected)
    _print_validation(summary)
    if args.validation_report is not None:
        report_path = args.validation_report.resolve()
        report_path.parent.mkdir(parents=True, exist_ok=True)
        report_path.write_text(json.dumps(summary, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
        print(f"Validation report: {report_path}")
    return 0 if summary["passed"] else 1


if __name__ == "__main__":
    sys.exit(main())
