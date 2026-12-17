"""Focused CPU regressions for the active cloud correctness patch (stdlib only).

Run: python cloud_shader_regression_tests.py [--source-root REPO]
Reuses the independent ExecPlan double oracle, checks active-source wiring, and
checks the cancellation-prone arithmetic in float32. It DOES NOT execute HLSL,
replace GPU/native validation, or change any ExecPlan milestone's status.
"""
from __future__ import annotations

import argparse
import math
from pathlib import Path
import struct
import unittest

from cloud_reference_tests import DiscreteHomogeneousSlab, HomogeneousSlab, ShellRayIntervals, SphereRayInterval, kOffsetTable

kEarthRadius = 6371000.0
kScale = 0.07 / (6000.0 / 128.0)
kSourceRoot = Path(__file__).resolve().parents[5]


def F32(value: float) -> float:
    return struct.unpack("f", struct.pack("f", value))[0]


def VisibleShell(origin: tuple, direction: tuple) -> tuple | None:
    """Independent double oracle; input is surface-relative, height=5 km, thickness=6 km."""
    p = (origin[0], origin[1] + kEarthRadius, origin[2])
    if math.hypot(*p) < kEarthRadius:
        return None
    planet = SphereRayInterval(p, direction, kEarthRadius)
    limit = math.inf
    if planet and planet[1] > max(planet[0], 0.0):
        limit = max(planet[0], 0.0)
    intervals = ShellRayIntervals(p, direction, kEarthRadius + 5000.0, kEarthRadius + 11000.0, limit)
    return intervals[0] if intervals else None


class CloudShaderRegression(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.shader = (kSourceRoot / "Engine/Res/Shaders/hlsl/Compute/volumetric_cloud.hlsl").read_text(encoding="utf-8-sig")
        cls.cpp = (kSourceRoot / "Engine/Src/Render/Features/VolumetricClouds.cpp").read_text(encoding="utf-8-sig")

    def test_meter_beer_quality_and_neutral_alpha(self):
        self.assertIn("kCloudCoefficientToPerMeter = 0.07 / (6000.0 / 128.0)", self.shader)
        self.assertIn("float3 BeerLambert", self.shader)
        self.assertIn("float3 sigma_t", self.shader)
        self.assertIn("BeerLambert(sample_sigma_t,segment_length)", self.shader)
        self.assertIn("dot(total_transmittance, kCloudLuminanceWeights)", self.shader)
        self.assertNotIn("length(total_transmittance)", self.shader)
        for density, ui_extinction, albedo in ((0.1, 1.0, 0.8), (0.0005, 200.0, 1.0), (0.1, 0.3, 0.0), (1.0, 0.0, 0.0)):
            sigma = density * ui_extinction * kScale
            expected = HomogeneousSlab(sigma, albedo, 1.0, 6000.0)
            for steps in (32, 64, 128):
                actual = DiscreteHomogeneousSlab(sigma, albedo, 1.0, 6000.0, steps)
                for a, e in zip(actual, expected):
                    self.assertAlmostEqual(a, e, delta=1.0e-12)
                self.assertAlmostEqual(sum(6000.0 / steps for _ in range(steps)), 6000.0)
        self.assertAlmostEqual(kScale * (6000.0 / 128.0), 0.07)
        for t in (0.0, 0.2, 0.6, 0.8, 0.999, 1.0):
            alpha = sum(F32(t * weight) for weight in (0.2126, 0.7152, 0.0722))
            self.assertAlmostEqual(alpha, t, delta=1.0e-7)
            self.assertAlmostEqual(0.3 + alpha * 0.8, 0.3 + t * 0.8, delta=1.0e-7)
        self.assertEqual(min(1.0, math.sqrt(3.0) * 0.8), 1.0)  # old thin-cloud error
        self.assertIn("CloudOneMinusTransmittance(optical_depth, cur_transmittance)", self.shader)
        for tau in (0.0, 1.0e-9, 1.0e-7, 1.0e-5, 0.000999):
            thin = F32(F32(tau) * F32(1.0 - F32(0.5 * tau) + F32(tau * tau / 6.0)))
            self.assertAlmostEqual(thin, -math.expm1(-tau), delta=max(1.0e-14, tau * 1.0e-6))

    def test_shell_planet_boundaries_and_precision(self):
        self.assertIn("_height + _thickness, outer", self.shader)
        self.assertIn("CloudPlanetHit(origin, direction, planet_distance)", self.shader)
        self.assertIn("CloudSphereDistanceSquared(p, cloud_zone.x)", self.shader)
        up, down, horizontal = (0.0, 1.0, 0.0), (0.0, -1.0, 0.0), (1.0, 0.0, 0.0)
        for height, direction, expected in (
            (0.0, up, (5000.0, 11000.0)), (0.0, down, None), (100.0, down, None),
            (5000.0, up, (0.0, 6000.0)), (5000.0, down, None),
            (8000.0, up, (0.0, 3000.0)), (8000.0, down, (0.0, 3000.0)),
            (11000.0, down, (0.0, 6000.0)), (11000.0, up, None), (11000.0, horizontal, None),
            (12000.0, down, (1000.0, 7000.0)), (12000.0, horizontal, None), (-1.0, up, None),
        ):
            self.assertEqual(VisibleShell((0.0, height, 0.0), direction), expected)
        # Actual expanded c / stable q arithmetic for a 1 cm ray toward the planet.
        # Shifting p.y by R first (the old path) erases this altitude in float32.
        h = F32(0.01)
        self.assertEqual(F32(kEarthRadius + h), kEarthRadius)
        c = F32(h * F32(h + 2.0 * kEarthRadius))
        b = F32(-h - kEarthRadius)
        root = F32(math.sqrt(F32(F32(b * b) - c)))
        q = F32(-b + root)
        self.assertAlmostEqual(F32(c / q), 0.01, delta=2.0e-9)
        for height in (5000.0, 8000.0, 11000.0):
            radius = kEarthRadius + height
            p = (radius * math.sin(0.02), radius * math.cos(0.02), 0.0)
            radial_fraction = (math.hypot(*p) - kEarthRadius - 5000.0) / 6000.0
            self.assertAlmostEqual(radial_fraction, (height - 5000.0) / 6000.0)
            # y-based height is materially wrong at this off-axis point.
            self.assertGreater(abs((p[1] - kEarthRadius - 5000.0) / 6000.0 - radial_fraction), 0.2)

    def test_light_segments_vacuum_and_guard_wiring(self):
        self.assertIn("CloudPlanetHit(p, toward_sun, planet_distance)", self.shader)
        self.assertIn("CloudShellInterval(p, toward_sun, interval)", self.shader)
        self.assertIn("density_integral += EvalDensity(sample_light_pos, GetHeightFrac(sample_light_pos, _CloudZone), light_step * 0.5, false) * segment_length", self.shader)
        self.assertNotIn("LIGHT_RAY_THINKNESS", self.shader)
        self.assertNotIn("MAIN_RAY_THINKNESS", self.shader)
        for length in (0.0, 13.0, 100.0, 1600.0):
            for steps in (4, 8, 16):
                column = sum(0.17 * length / steps for _ in range(steps))
                self.assertAlmostEqual(column, 0.17 * length)
                self.assertAlmostEqual(math.exp(-kScale * column), HomogeneousSlab(kScale * 0.17, 0.0, 1.0, length)[0])
        self.assertEqual(VisibleShell((0.0, 10987.0, 0.0), (0.0, 1.0, 0.0)), (0.0, 13.0))
        self.assertAlmostEqual(1600.0 * kScale / 0.07, 34.13333333333333)  # intentional shadow-strength compatibility change
        self.assertEqual(HomogeneousSlab(0.0, 0.0, 1.0, 6000.0), (1.0, 0.0))
        self.assertIn("_Threshold >= 1.0", self.shader)
        self.assertIn("height_frac <= 0.0 || height_frac >= 1.0", self.shader)
        self.assertIn("light_length_squared > 1.0e-12", self.shader)
        self.assertIn("if (has_directional_light)", self.shader)
        self.assertNotIn("normalize(_MainlightWorldPosition.xyz)", self.shader)
        self.assertIn("if (depth < 0.99)", self.shader)  # sky-only masking remains

    def test_tile_dispatch_two_ceil_divisions(self):
        self.assertIn("(rt_desc._width + 3u) / 4u", self.cpp)
        self.assertIn("(rt_desc._height + 3u) / 4u", self.cpp)
        self.assertEqual(set(kOffsetTable), {(x, y) for x in range(4) for y in range(4)})
        # Per-axis coverage plus Cartesian 16 offsets verifies the whole rectangle.
        # Include 8x8 overdispatch: the old logical >>2 fails for 32n+1..3.
        for size in (*range(1, 98), 321, 322, 323, 1081, 1921):
            counts = [0] * size
            logical_threads = (size + 3) // 4
            groups = (logical_threads + 7) // 8
            for offset in range(4):
                for tid in range(groups * 8):
                    pixel = tid * 4 + offset
                    if pixel < size:
                        counts[pixel] += 1
            self.assertTrue(all(count == 1 for count in counts), size)
        for size in (33, 34, 35, 65, 66, 67, 321, 322, 323):
            old_groups = ((size >> 2) + 7) // 8
            self.assertLess(old_groups * 8 * 4, size)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source-root", type=Path, default=kSourceRoot)
    args, remaining = parser.parse_known_args()
    kSourceRoot = args.source_root
    unittest.main(argv=[__file__, *remaining], verbosity=2)
