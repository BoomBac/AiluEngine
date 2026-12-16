"""Scene-local visual recipes against a deterministic Automation owner double."""
import copy
import json
import unittest

from ailu.visuals import Visuals, kLight, kTransform, kCamera, kRotation, kProjection, kIntensity

kScene = "11111111-1111-4111-8111-111111111111"
kSun = "22222222-2222-4222-8222-222222222222"
kCameraGuid = "33333333-3333-4333-8333-333333333333"


class Owner:
    def __init__(self):
        self.guid = kScene
        self.revision = 1
        self.objects = {
            kSun: {"name": "Owned Sun", kLight: {
                "_type": "kDirectional", "_light._light_color": {"type": "color", "space": "srgb", "value": [1, 1, 1, 1]},
                "_light._use_color_temperature": False, kIntensity: 0, "_light._intensity_unit": "kLux",
                "_shadow._is_cast_shadow": False}, kTransform: {kRotation: [0, 0, 0, 1]}},
            kCameraGuid: {"name": "Camera", kCamera: {kProjection: 1}},
        }
        self.previews = 0
        self.applies = 0

    def Call(self, method):
        assert method == "editor.get_state"
        return {"editor_mode": "edit", "scene_guid": self.guid, "scene_edit_revision": self.revision}

    def Inspect(self, guid, **kwargs):
        obj = self.objects[guid]
        return {"name": obj["name"], "components": [
            {"type": kind, "properties": {path: copy.deepcopy(obj[kind][path]) for path in obj[kind]}}
            for kind in obj if kind != "name"
        ]}

    def Plan(self):
        owner = self

        class Transaction:
            def __init__(self):
                self.ops = []

            def SetProperty(self, guid, kind, path, value):
                self.ops.append((guid, kind, path, copy.deepcopy(value)))

            def Preview(self):
                owner.previews += 1
                return {"operations": copy.deepcopy(self.ops)}

            def Apply(self):
                owner.applies += 1
                for guid, kind, path, value in self.ops:
                    owner.objects[guid][kind][path] = value
                owner.revision += 1

        return Transaction()


class VisualTests(unittest.TestCase):
    def setUp(self):
        self.owner = Owner()
        self.visuals = Visuals(self.owner)
        self.initial = self.visuals.Capture(self.owner, kSun)

    def ApplyPreset(self, name, state, **kwargs):
        change = self.visuals.Preview(name, self.owner, state=state, **kwargs)
        return self.visuals.Apply(change)

    def test_switch_restore_and_repeat(self):
        original = copy.deepcopy(self.owner.objects)
        state = self.ApplyPreset("stylized-outdoor", self.initial)
        self.assertGreater(self.owner.objects[kSun][kLight][kIntensity], 0)
        state = json.loads(json.dumps(state))
        repeat = self.visuals.Preview("stylized-outdoor", self.owner, state=state)
        self.assertEqual(repeat.preview, {"no_change": True})
        state = self.visuals.Apply(repeat)
        self.assertEqual(self.owner.applies, 1)
        state = self.ApplyPreset("cozy-interior", state)
        state = self.ApplyPreset("2d-unlit", state, camera_guid=kCameraGuid)
        self.assertEqual(self.owner.objects[kSun][kLight][kIntensity], 0)
        self.assertEqual(self.owner.objects[kCameraGuid][kCamera][kProjection], 0)
        self.visuals.Restore(self.owner, state)
        self.assertEqual(self.owner.objects, original)

    def test_camera_switch_and_return_to_3d(self):
        state = self.ApplyPreset("2d-unlit", self.initial, camera_guid=kCameraGuid)
        state = self.ApplyPreset("stylized-outdoor", state)
        self.assertEqual(self.owner.objects[kCameraGuid][kCamera][kProjection], 1)
        self.assertIsNone(state["camera_guid"])
        self.visuals.Restore(self.owner, state)

    def test_revision_and_field_conflicts(self):
        state = self.ApplyPreset("stylized-outdoor", self.initial)
        self.owner.revision += 1
        with self.assertRaises(ValueError):
            self.visuals.PreviewRestore(self.owner, state)
        self.owner.revision -= 1
        self.owner.objects[kSun][kLight][kIntensity] = 123
        with self.assertRaisesRegex(ValueError, "manually modified"):
            self.visuals.PreviewRestore(self.owner, state)

    def test_camera_conflict_between_preview_and_apply(self):
        state = self.ApplyPreset("2d-unlit", self.initial, camera_guid=kCameraGuid)
        change = self.visuals.PreviewRestore(self.owner, state)
        self.owner.objects[kCameraGuid][kCamera][kProjection] = 1
        with self.assertRaisesRegex(ValueError, "manually modified"):
            self.visuals.Apply(change)

    def test_new_camera_conflict_between_preview_and_apply(self):
        change = self.visuals.Preview("2d-unlit", self.owner, state=self.initial, camera_guid=kCameraGuid)
        self.owner.objects[kCameraGuid][kCamera][kProjection] = 0
        with self.assertRaisesRegex(ValueError, "manually modified"):
            self.visuals.Apply(change)

    def test_requires_explicit_inactive_light_and_camera(self):
        self.owner.objects[kSun][kLight][kIntensity] = 1
        with self.assertRaisesRegex(ValueError, "zero-intensity"):
            self.visuals.Capture(self.owner, kSun)
        with self.assertRaises(ValueError):
            self.visuals.Preview("2d-unlit", self.owner, state=self.initial)
        with self.assertRaises(ValueError):
            self.visuals.Preview("unknown", self.owner, state=self.initial)

    def test_restore_preview_is_read_only(self):
        state = self.ApplyPreset("stylized-outdoor", self.initial)
        before = copy.deepcopy(self.owner.objects)
        change = self.visuals.PreviewRestore(self.owner, state)
        self.assertTrue(change.affected_fields)
        self.assertTrue(change.diagnostics)
        self.assertEqual(before, self.owner.objects)
        self.visuals.Apply(change)
        with self.assertRaises(ValueError):
            self.visuals.Apply(change)


if __name__ == "__main__":
    unittest.main()
