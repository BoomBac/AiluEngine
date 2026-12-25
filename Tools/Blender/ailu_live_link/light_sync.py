from mathutils import Vector
import math

from . import coordinate, identity, protocol


def SunAngularRadiusDegrees(light):
    """Blender Sun angle is a full diameter in radians; Engine stores an angular radius in degrees."""
    angle = float(light.angle)
    if not math.isfinite(angle) or not 0.0 <= angle <= math.pi:
        raise ValueError("Sun angular diameter must be finite and between zero and pi radians")
    return math.degrees(angle * 0.5)


def export_light(obj, link):
    light = obj.data
    if light.type not in {"SUN", "POINT", "SPOT", "AREA"}:
        return
    direction = coordinate.blender_to_ailu_direction(
        obj.matrix_world.to_3x3() @ Vector((0.0, 0.0, -1.0)))
    value = {
        "guid": identity.get_guid(obj),
        "type": light.type,
        "color": list(light.color),
        "use_temperature": bool(getattr(light, "use_temperature", False)),
        "temperature_kelvin": float(getattr(light, "temperature", 6500.0)),
        "energy": float(light.energy) * (2.0 ** float(getattr(light, "exposure", 0.0))),
        "range": float(getattr(light, "cutoff_distance", 0.0))
                 if getattr(light, "use_custom_distance", False) else 0.0,
        "radius": SunAngularRadiusDegrees(light) if light.type == "SUN" else float(getattr(light, "shadow_soft_size", 0.05)),
        "inner_angle_degrees": float(getattr(light, "spot_size", 0.785398) * 57.2957795 *
                                     (1.0 - getattr(light, "spot_blend", 0.0))),
        "outer_angle_degrees": float(getattr(light, "spot_size", 0.785398) * 57.2957795),
        "width": float(getattr(light, "size", 1.0)),
        "height": float(getattr(light, "size_y", getattr(light, "size", 1.0))),
        "shape": str(getattr(light, "shape", "RECTANGLE")),
        "direction": list(direction),
    }
    link.send_json(protocol.LIGHT_UPSERT, value)
