"""CPU-only Blender Sun unit regression. Run with factory startup; no source scene, rendering or GPU work."""
import math
from pathlib import Path
import sys
from types import SimpleNamespace

root = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(root / 'Tools/Blender'))
from ailu_live_link.light_sync import SunAngularRadiusDegrees


def Main():
    checks = 0
    for angle, expected in ((0., 0.), (math.radians(5.), 2.5), (math.pi, 90.), (1e-8, math.degrees(5e-9))):
        actual = SunAngularRadiusDegrees(SimpleNamespace(angle=angle, shadow_soft_size=999.))
        assert math.isclose(actual, expected, rel_tol=1e-12, abs_tol=1e-15)
        checks += 1
    for angle in (-1e-6, math.pi + 1e-6, math.inf, -math.inf, math.nan):
        try:
            SunAngularRadiusDegrees(SimpleNamespace(angle=angle))
        except ValueError:
            checks += 1
        else:
            raise AssertionError('Invalid angular diameter accepted')
    print(f'LIGHT_UNIT_CPU PASS checks={checks}')


if __name__ == '__main__':
    Main()
