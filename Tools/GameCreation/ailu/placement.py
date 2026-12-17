"""Bounded scene placement using catalog bounds and explicit triangle ground queries."""
import copy
import json
import math
import random
import uuid

from .sdk import _Guid, _Vector, _CheckScene


kMaxCandidates = 256
kIdentityRotation = (0, 0, 0, 1)


def _Number(value, name, minimum=None):
    if type(value) not in (int, float) or not math.isfinite(value) or minimum is not None and value < minimum:
        raise ValueError(f"{name} must be a finite number" + (f" >= {minimum}" if minimum is not None else ""))
    return value


def _Rotation(value):
    rotation = _Vector(value, 4)
    if not math.isclose(sum(x * x for x in rotation), 1.0, abs_tol=1e-5):
        raise ValueError("Rotation must be a unit xyzw quaternion")
    return rotation


def _RotatedBounds(bounds, rotation, scale):
    """Transform all eight local corners about the authored pivot."""
    if not isinstance(bounds, dict) or bounds.get("unit") != "m" or bounds.get("space") != "local":
        raise ValueError("Placement requires measured local bounds in meters")
    lower = _Vector(bounds.get("min"), 3)
    upper = _Vector(bounds.get("max"), 3)
    if any(a > b for a, b in zip(lower, upper)):
        raise ValueError("Bounds are inverted")
    x, y, z, w = rotation
    corners = []
    for px in (lower[0], upper[0]):
        for py in (lower[1], upper[1]):
            for pz in (lower[2], upper[2]):
                vx, vy, vz = px * scale[0], py * scale[1], pz * scale[2]
                # Rotate v by q using v + 2w(q.xyz cross v) + 2(q.xyz cross (q.xyz cross v)).
                tx, ty, tz = 2 * (y * vz - z * vy), 2 * (z * vx - x * vz), 2 * (x * vy - y * vx)
                corners.append((vx + w * tx + y * tz - z * ty,
                                vy + w * ty + z * tx - x * tz,
                                vz + w * tz + x * ty - y * tx))
    return tuple(min(c[i] for c in corners) for i in range(3)), tuple(max(c[i] for c in corners) for i in range(3))


def _FootprintDistance(a, b):
    """Return the gap between horizontal AABBs and whether their interiors overlap."""
    dx = max(a[0] - b[2], b[0] - a[2])
    dz = max(a[1] - b[3], b[1] - a[3])
    return math.hypot(max(dx, 0), max(dz, 0)), dx < 0 and dz < 0


class Placement:
    """Append-only layout bound to one Scene revision. Positions refer to the asset pivot."""

    def __init__(self, scene, catalog):
        self._scene = scene
        self._catalog = catalog
        self._plan = scene.Plan()
        self._guid, self._revision = scene.guid, scene.revision
        self._assets = {}
        self._placements = []
        self._boxes = []
        self._ground_samples = []
        self._rejected = {}
        self._attempts = 0
        self._preview_signature = None
        self._submitted = False

    def _CheckBinding(self):
        if self._scene.guid != self._guid or self._scene.revision != self._revision:
            raise ValueError("Scene handle changed; create a new layout")

    def _Asset(self, identifier):
        record = self._catalog.GetCurrent(identifier)
        if record.get("stale") or record.get("metadata_status") != "ready":
            raise ValueError("Asset metadata is unavailable or stale")
        guid = _Guid(record["guid"])
        if record["type"] not in ("Ailu.Render.Mesh", "Ailu.PrefabAssetDocument"):
            raise ValueError("Placement supports static Mesh or Prefab assets")
        if record["type"] == "Ailu.Render.Mesh" and record.get("geometry_source_matches") is not True:
            raise ValueError("Mesh bounds are not proven to match the published snapshot; reimport or measure and refresh")
        if type(record.get("revision")) is not int or record["revision"] < 0:
            raise ValueError("Placement requires a published asset revision")
        snapshot = {key: copy.deepcopy(record.get(key)) for key in ("guid", "uri", "type", "revision", "published_revision", "source_hash", "bounds", "bounds_basis", "artifact_key",
                                                                    "snapshot_source_matches", "geometry_source_matches", "prefab_member_count", "prefab_root_index")}
        if guid in self._assets and self._assets[guid] != snapshot:
            raise ValueError("Asset changed during layout; create a new layout")
        if record["type"] == "Ailu.PrefabAssetDocument":
            if type(record.get("published_revision")) is not int or record["published_revision"] <= 0:
                raise ValueError("Prefab layout requires a published resource revision")
            count, root = record.get("prefab_member_count"), record.get("prefab_root_index")
            if type(count) is not int or type(root) is not int or not 0 <= root < count <= kMaxCandidates:
                raise ValueError("Prefab layout requires authoritative member count and root index")
        return snapshot

    def _Reject(self, reason):
        self._rejected[reason] = self._rejected.get(reason, 0) + 1
        return None

    def _Place(self, record, xz, ground_guid, *, name, ray_start_y, max_distance, rotation, scale, min_spacing, region, min_up):
        self._CheckBinding()
        if self._submitted:
            raise ValueError("This layout has already been submitted")
        if self._attempts >= kMaxCandidates:
            raise ValueError("Layout exceeds the 256 candidate budget")
        x, z = _Vector(xz, 2)
        ray_start_y = _Number(ray_start_y, "ray_start_y")
        max_distance = _Number(max_distance, "max_distance", 0.000001)
        if max_distance > 100000:
            raise ValueError("max_distance exceeds the scene raycast limit of 100000 meters")
        min_spacing = _Number(min_spacing, "min_spacing", 0)
        min_up = _Number(min_up, "min_up", 0)
        if min_up > 1:
            raise ValueError("min_up must be <= 1")
        rotation = _Rotation(rotation)
        scale = _Vector(scale, 3, positive=True)
        lower, upper = _RotatedBounds(record["bounds"], rotation, scale)
        box = (x + lower[0], z + lower[2], x + upper[0], z + upper[2])
        if not isinstance(name, str) or not name or len(name.encode("utf-8")) > 256:
            raise ValueError("A bounded entity name is required")
        ground_guid = _Guid(ground_guid)
        self._attempts += 1
        self._preview_signature = None
        if region and (box[0] < region[0] or box[1] < region[1] or box[2] > region[2] or box[3] > region[3]):
            return self._Reject("outside_region")
        for previous in self._boxes:
            distance, overlap = _FootprintDistance(box, previous)
            if overlap or distance + 1e-8 < min_spacing:
                return self._Reject("spacing")
        query = {"scene_guid": self._scene.guid, "expected_scene_revision": self._scene.revision,
                 "ground_entity_guid": ground_guid, "origin": [x, ray_start_y, z], "direction": [0, -1, 0],
                 "max_distance": max_distance}
        hit = self._scene._game.Call("scene.raycast", query)
        if hit.get("scene_guid") != self._scene.guid or hit.get("scene_edit_revision") != self._scene.revision:
            raise ValueError("Ground query returned a different Scene revision")
        if type(hit.get("hit")) is not bool:
            raise ValueError("Ground query did not establish a hit result")
        if not hit["hit"]:
            return self._Reject("no_ground")
        if hit.get("entity_guid") != ground_guid or hit.get("precision") != "triangle":
            raise ValueError("Ground query did not establish the requested triangle surface")
        point = _Vector(hit.get("point"), 3)
        normal = _Vector(hit.get("normal"), 3)
        length = math.sqrt(sum(v * v for v in normal))
        tolerance = 1e-3 * max(1, max_distance)
        if (abs(point[0] - x) > tolerance or abs(point[2] - z) > tolerance or
                point[1] > ray_start_y + tolerance or point[1] < ray_start_y - max_distance - tolerance or
                not math.isfinite(length) or abs(length - 1) > 1e-3):
            raise ValueError("Ground query returned an inconsistent point or normal")
        if normal[1] < min_up:
            return self._Reject("slope")
        position = [x, point[1] - lower[1], z]
        count = record.get("prefab_member_count") if record["type"] == "Ailu.PrefabAssetDocument" else 1
        if len(self._plan._reserved_guids) + count > kMaxCandidates:
            raise ValueError("Layout exceeds the 256 entity budget")
        if record["type"] == "Ailu.Render.Mesh":
            entity = self._plan.Spawn(name, mesh=record["uri"], position=position, rotation=rotation, scale=scale)
        else:
            guids = [str(uuid.uuid4()) for _ in range(count)]
            self._plan.InstantiatePrefab(record["uri"], guids, record["published_revision"])
            entity = guids[record["prefab_root_index"]]
            self._plan.SetProperty(entity, "Ailu.ECS.TagComponent", "_name", name)
            for path, value in (("_local_transform._position", position), ("_local_transform._rotation", rotation),
                                ("_local_transform._scale", scale)):
                self._plan.SetProperty(entity, "Ailu.ECS.TransformComponent", path, value)
        self._assets[record["guid"]] = copy.deepcopy(record)
        self._boxes.append(box)
        self._ground_samples.append((copy.deepcopy(query), copy.deepcopy(point), copy.deepcopy(normal)))
        placement = {"asset_guid": record["guid"], "entity": entity, "position": position, "rotation": rotation,
                     "scale": scale, "ground_guid": ground_guid, "ground_point": point, "normal": normal,
                     "footprint": list(box)}
        self._placements.append(placement)
        return copy.deepcopy(placement)

    def PlaceOnGround(self, asset, xz, ground_guid, *, name, ray_start_y, max_distance, rotation=kIdentityRotation,
                      scale=(1, 1, 1), min_spacing=0, min_up=0.5):
        record = self._Asset(asset)
        return self._Place(record, xz, ground_guid, name=name, ray_start_y=ray_start_y, max_distance=max_distance,
                           rotation=rotation, scale=scale, min_spacing=min_spacing, region=None, min_up=min_up)

    def PlaceAlongPath(self, asset, points_xz, count, ground_guid, *, name, ray_start_y, max_distance,
                       rotation=kIdentityRotation, scale=(1, 1, 1), min_spacing=0, min_up=0.5):
        if not isinstance(name, str) or not name:
            raise ValueError("A name prefix is required")
        if type(count) is not int or not 1 <= count <= kMaxCandidates - self._attempts:
            raise ValueError("Path count exceeds the remaining candidate budget")
        if not isinstance(points_xz, (list, tuple)) or not 2 <= len(points_xz) <= kMaxCandidates:
            raise ValueError("Path requires 2..256 points")
        points = [_Vector(point, 2) for point in points_xz]
        lengths = [math.dist(a, b) for a, b in zip(points, points[1:])]
        if any(length <= 0 or not math.isfinite(length) for length in lengths):
            raise ValueError("Path segments must have finite positive length")
        total = sum(lengths)
        if not math.isfinite(total):
            raise ValueError("Path length is too large")
        record = self._Asset(asset)
        initial = len(self._placements)
        for index in range(count):
            distance = total * index / (count - 1) if count > 1 else 0
            segment = 0
            while segment < len(lengths) - 1 and distance > lengths[segment]:
                distance -= lengths[segment]
                segment += 1
            t = min(1, distance / lengths[segment])
            point = [points[segment][axis] + t * (points[segment + 1][axis] - points[segment][axis]) for axis in range(2)]
            self._Place(record, point, ground_guid, name=f"{name}_{index}", ray_start_y=ray_start_y, max_distance=max_distance,
                        rotation=rotation, scale=scale, min_spacing=min_spacing, region=None, min_up=min_up)
        return dict(self.Report(), requested=count, added=len(self._placements) - initial,
                    complete=len(self._placements) - initial == count)

    def Scatter(self, asset, bounds_xz, count, ground_guid, *, name, seed, ray_start_y, max_distance,
                min_spacing, max_attempts=None, density=None, rotation=kIdentityRotation, scale=(1, 1, 1), min_up=0.5):
        if not isinstance(name, str) or not name:
            raise ValueError("A name prefix is required")
        if not isinstance(bounds_xz, (list, tuple)) or len(bounds_xz) != 2:
            raise ValueError("Region requires [(min_x,min_z),(max_x,max_z)]")
        lower, upper = (_Vector(point, 2) for point in bounds_xz)
        if any(a >= b for a, b in zip(lower, upper)):
            raise ValueError("Region bounds must have positive area")
        if density is not None:
            if count is not None:
                raise ValueError("Specify either count or density, not both")
            density = _Number(density, "density", 0.000001)
            area = (upper[0] - lower[0]) * (upper[1] - lower[1])
            if not math.isfinite(area * density) or area * density > kMaxCandidates:
                raise ValueError("Density exceeds the candidate budget")
            count = math.floor(area * density)
        if max_attempts is None:
            max_attempts = kMaxCandidates - self._attempts
        if (type(count) is not int or type(max_attempts) is not int or type(seed) is not int or
                not 1 <= count <= max_attempts <= kMaxCandidates - self._attempts):
            raise ValueError("Scatter count/attempts exceed the remaining candidate budget; seed must be an integer")
        record = self._Asset(asset)
        rng = random.Random(seed)
        accepted = 0
        region = (lower[0], lower[1], upper[0], upper[1])
        for _ in range(max_attempts):
            point = [rng.uniform(lower[axis], upper[axis]) for axis in range(2)]
            result = self._Place(record, point, ground_guid, name=f"{name}_{accepted}", ray_start_y=ray_start_y,
                                 max_distance=max_distance, rotation=rotation, scale=scale, min_spacing=min_spacing,
                                 region=region, min_up=min_up)
            if result is not None:
                accepted += 1
                if accepted == count:
                    break
        return dict(self.Report(), requested=count, added=accepted, complete=accepted == count)

    def Report(self):
        return {"scene_guid": self._guid, "scene_revision": self._revision, "attempts": self._attempts,
                "accepted": len(self._placements), "rejected": dict(self._rejected), "placements": copy.deepcopy(self._placements),
                "scope": "pivot ray and planned horizontal AABB spacing; footprint ground contact and existing scene collision are not tested"}

    def _VerifyAssets(self):
        for guid, previous in self._assets.items():
            if self._Asset(guid) != previous:
                raise ValueError("Asset changed since layout review; create a new layout")

    def _VerifyGround(self):
        # Scene revision protects transforms. A ground Mesh can also be republished without a Scene edit.
        for query, point, normal in self._ground_samples:
            hit = self._scene._game.Call("scene.raycast", query)
            if (hit.get("scene_guid") != self._scene.guid or hit.get("scene_edit_revision") != self._scene.revision or
                    hit.get("hit") is not True or hit.get("entity_guid") != query["ground_entity_guid"] or
                    hit.get("precision") != "triangle" or hit.get("point") != point or hit.get("normal") != normal):
                raise ValueError("Ground changed since layout sampling; create a new layout")

    def _Signature(self):
        return json.dumps(self._plan._Arguments(), sort_keys=True, allow_nan=False)

    def Preview(self):
        self._CheckBinding()
        _CheckScene(self._scene._game, self._guid, self._revision)
        if self._submitted:
            raise ValueError("This layout has already been submitted")
        self._VerifyAssets()
        self._VerifyGround()
        result = self._plan.Preview()
        self._preview_signature = self._Signature()
        return {"transaction": result, "layout": self.Report()}

    def Apply(self):
        self._CheckBinding()
        _CheckScene(self._scene._game, self._guid, self._revision)
        if self._submitted or self._preview_signature is None or self._preview_signature != self._Signature():
            raise ValueError("Preview this exact layout before applying")
        self._VerifyAssets()
        self._VerifyGround()
        self._submitted = True  # Never replay an uncertain submission.
        return self._plan.Apply()

    place_on_ground = PlaceOnGround
    place_along_path = PlaceAlongPath
    scatter = Scatter
    preview = Preview
    apply = Apply
