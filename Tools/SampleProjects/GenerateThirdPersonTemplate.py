"""Generate assets, animation state machine, input, HUD, scene, config, and notices for the third-person template.

Uses the open-source GDQuest Mannequiny character (CC-BY 4.0 art, 45-bone UE-style rig, 11 in-place animations).
This script is self-contained (stdlib only) and produces deterministic GUIDs and valid AiluEngine asset documents.
Mannequiny.fbx and Assets/Animations/{Mannequiny_Skeleton,Idle,Walk,Run,Sprint,CrouchIdle,CrouchWalk,
JumpStart,JumpLoop,JumpLand,Roll,Cheer}.alasset must already be exported via ExportMannequiny.exe.
"""

from __future__ import annotations

import hashlib
import json
import math
from pathlib import Path
import struct
import zlib

ROOT = Path(__file__).resolve().parents[2] / "Engine/Res/ProjTemplate/third-person"
ASSETS = ROOT / "Assets"

# Built-in engine asset GUIDs from Engine/Res/assetdb.alasset
ENGINE_CUBE_GUID = "d137d2a7-0d2b-40bc-9c76-6d2708923869"
ENGINE_STANDARD_SHADER_GUID = "60fb44b6-864f-4c6a-b49b-f4b26829b57d"

# Fixed GUIDs matching ExportMannequiny.cpp
SKELETON_GUID = "c4a8f1e2-7b3d-5c09-a602-000000000001"
MANNEQUIN_PARTS = [
    ("MannequinBody",   "Mannequin_Body",   "c4a8f1e2-7b3d-5c09-a602-000000000002", "MannequinBody"),
    ("MannequinJoints", "Mannequin_Joints", "c4a8f1e2-7b3d-5c09-a602-000000000003", "MannequinJoints"),
    ("MannequinVisor",  "Mannequin_Visor",  "c4a8f1e2-7b3d-5c09-a602-000000000004", "MannequinVisor"),
]

CLIPS = {
    "Idle":       "c4a8f1e2-7b3d-5c09-a602-000000000101",
    "Walk":       "c4a8f1e2-7b3d-5c09-a602-000000000102",
    "Run":        "c4a8f1e2-7b3d-5c09-a602-000000000103",
    "Sprint":     "c4a8f1e2-7b3d-5c09-a602-000000000104",
    "CrouchIdle": "c4a8f1e2-7b3d-5c09-a602-000000000105",
    "CrouchWalk": "c4a8f1e2-7b3d-5c09-a602-000000000106",
    "JumpStart":  "c4a8f1e2-7b3d-5c09-a602-000000000107",
    "JumpLoop":   "c4a8f1e2-7b3d-5c09-a602-000000000108",
    "JumpLand":   "c4a8f1e2-7b3d-5c09-a602-000000000109",
    "Roll":       "c4a8f1e2-7b3d-5c09-a602-000000000110",
    "Cheer":      "c4a8f1e2-7b3d-5c09-a602-000000000111",
}

def guid(key: str) -> str:
    digest = hashlib.sha256(f"third-person-template-v3/{key}".encode("utf-8")).hexdigest()
    return f"{digest[:8]}-{digest[8:12]}-5{digest[13:16]}-a{digest[17:20]}-{digest[20:32]}"

def fnv1a32(text: str) -> int:
    h = 2166136261
    for b in text.encode("utf-8"):
        h = ((h ^ b) * 16777619) & 0xFFFFFFFF
    return h

def write_json(path: Path, data: dict) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, indent=2) + "\n", encoding="utf-8")

def write_png_rgba(path: Path, width: int, height: int, pixels: bytes) -> None:
    def chunk(tag: bytes, data: bytes) -> bytes:
        crc = zlib.crc32(tag + data) & 0xFFFFFFFF
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", crc)

    raw = bytearray()
    stride = width * 4
    for y in range(height):
        raw.append(0)
        raw.extend(pixels[y * stride : (y + 1) * stride])
    ihdr = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(bytes(raw), 6)) + chunk(b"IEND", b"")
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(png)

def generate_textures() -> str:
    # Procedural metric gym floor grid texture
    size = 512
    buf = bytearray(size * size * 4)
    for y in range(size):
        for x in range(size):
            checker = ((x // 256) + (y // 256)) % 2
            base = 205 if checker == 0 else 196
            minor = (x % 64 < 2) or (y % 64 < 2)
            major = (x % 256 < 4) or (y % 256 < 4)
            border = (x < 3 or x >= size - 3 or y < 3 or y >= size - 3)
            if border or major:
                r, g, b = 128, 138, 152
            elif minor:
                r, g, b = 172, 178, 186
            else:
                r, g, b = base, base + 2, base + 5
            i = (y * size + x) * 4
            buf[i : i + 4] = bytes((r, g, b, 255))
    write_png_rgba(ASSETS / "Textures/GymGridDiffuse.png", size, size, bytes(buf))
    grid_guid = guid("texture/GymGridDiffuse")
    write_json(
        ASSETS / "Textures/GymGridDiffuse.alasset",
        {
            "_header": {
                "_format_version": 1,
                "_guid": grid_guid,
                "_asset_type": "Ailu::Render::Texture2D",
                "_asset_name": "GymGridDiffuse",
                "_dependencies": [],
            },
            "_file": "GymGridDiffuse.png",
            "_import_setting": {
                "_content": "kColor",
                "_is_srgb": True,
                "_generate_mipmap": True,
                "_is_readable": False,
                "_max_size": "k1024x1024",
                "_compression": "kAuto",
                "_compression_quality": "kNormal",
                "_sampler_desc": {
                    "_filter": "kAnisotropic",
                    "_address_u": "kRepeat",
                    "_address_v": "kRepeat",
                    "_address_w": "kRepeat",
                },
            },
        },
    )
    return grid_guid

def generate_mannequin_mesh_assets() -> None:
    for asset_name, inner_name, mesh_guid, _ in MANNEQUIN_PARTS:
        write_json(
            ASSETS / f"Meshes/{asset_name}.alasset",
            {
                "_header": {
                    "_format_version": 1,
                    "_guid": mesh_guid,
                    "_asset_type": "Ailu::Render::SkeletonMesh",
                    "_asset_name": asset_name,
                    "_dependencies": [{"_guid": SKELETON_GUID, "_type": "kRuntime"}],
                },
                "_file": "Mannequiny.fbx",
                "_inner_file_name": inner_name,
                "_import_setting": {
                    "_is_recalculate_normals": False,
                    "_import_flag": 9,
                    "_is_combine_mesh": False,
                    "_mesh_name": inner_name,
                    "_animation_stack_index": 0,
                    "_import_all_animation_stacks": False,
                    "_skeleton": SKELETON_GUID,
                },
                "_skeleton": SKELETON_GUID,
                "_materials": [],
                "_embedded_materials": [],
                "_material_identity_version": 1,
            },
        )

def make_material(
    name: str,
    albedo: list[float],
    roughness: float,
    metallic: float = 0.0,
    emission: list[float] | None = None,
    albedo_tex: str = "",
) -> str:
    mat_guid = guid(f"material/{name}")
    deps = [{"_guid": ENGINE_STANDARD_SHADER_GUID, "_type": "kRuntime"}]
    sampler_mask = 0
    if albedo_tex:
        deps.append({"_guid": albedo_tex, "_type": "kRuntime"})
        sampler_mask = 1
    if emission is None:
        emission = [0.0, 0.0, 0.0, 1.0]
    write_json(
        ASSETS / f"Materials/{name}.alasset",
        {
            "_header": {
                "_format_version": 1,
                "_guid": mat_guid,
                "_asset_type": "Ailu::Render::Material",
                "_asset_name": name,
                "_dependencies": deps,
            },
            "_shader_guid": ENGINE_STANDARD_SHADER_GUID,
            "_keywords": [],
            "_uint_properties": [
                {"_name": "_MaterialID", "_value": 0},
                {"_name": "_SamplerMask", "_value": sampler_mask},
                {"_name": "_cull", "_value": 0},
                {"_name": "_surface", "_value": 0},
            ],
            "_float_properties": [
                {"_name": "_AlphaCulloff", "_value": 0},
                {"_name": "_Anisotropy", "_value": 0},
                {"_name": "_IOR", "_value": 1.45},
                {"_name": "_MaterialID", "_value": 0},
                {"_name": "_MetallicValue", "_value": metallic},
                {"_name": "_RoughnessValue", "_value": roughness},
                {"_name": "_SamplerMask", "_value": sampler_mask},
                {"_name": "_Transmission", "_value": 0},
            ],
            "_vector_properties": [
                {"_name": "_AlbedoValue", "_value": albedo},
                {"_name": "_EmissionValue", "_value": emission},
                {"_name": "_SpecularValue", "_value": [0.04, 0.04, 0.04, 0]},
            ],
            "_int_vector_properties": [],
            "_texture_properties": [
                {"_name": "_AlbedoTex", "_texture_guid": albedo_tex},
                {"_name": "_EmissionTex", "_texture_guid": ""},
                {"_name": "_NormalTex", "_texture_guid": ""},
                {"_name": "_RoughnessTex", "_texture_guid": ""},
                {"_name": "_MetallicTex", "_texture_guid": ""},
                {"_name": "_SpecularTex", "_texture_guid": ""},
            ],
        },
    )
    return mat_guid

def generate_blendspaces_and_controller() -> str:
    loco_bs_guid = guid("blendspace/LocomotionBlendSpace")
    ctrl_guid = guid("controller/ThirdPersonController")

    # Separate gait BlendSpace (Walk, Run, Sprint) - all 3 share exact left/right foot phase!
    write_json(
        ASSETS / "Animations/LocomotionBlendSpace.alasset",
        {
            "_header": {
                "_format_version": 1,
                "_guid": loco_bs_guid,
                "_asset_type": "Ailu::BlendSpaceAsset",
                "_asset_name": "LocomotionBlendSpace",
                "_dependencies": [
                    {"_guid": CLIPS["Walk"], "_type": "kRuntime"},
                    {"_guid": CLIPS["Run"], "_type": "kRuntime"},
                    {"_guid": CLIPS["Sprint"], "_type": "kRuntime"},
                ],
            },
            "_samples": [
                {"_clip": CLIPS["Walk"], "_position": [1.95, 0.0]},
                {"_clip": CLIPS["Run"], "_position": [6.75, 0.0]},
                {"_clip": CLIPS["Sprint"], "_position": [8.00, 0.0]},
            ],
            "_x_range": [1.5, 8.5],
            "_y_range": [0.0, 1.0],
            "_is_2d": False,
        },
    )

    params = [
        {"_name": "Speed", "_name_hash": fnv1a32("Speed"), "_type": "kFloat"},
        {"_name": "Grounded", "_name_hash": fnv1a32("Grounded"), "_type": "kBool"},
        {"_name": "VerticalSpeed", "_name_hash": fnv1a32("VerticalSpeed"), "_type": "kFloat"},
        {"_name": "Crouching", "_name_hash": fnv1a32("Crouching"), "_type": "kBool"},
        {"_name": "JumpTrigger", "_name_hash": fnv1a32("JumpTrigger"), "_type": "kTrigger"},
        {"_name": "RollTrigger", "_name_hash": fnv1a32("RollTrigger"), "_type": "kTrigger"},
        {"_name": "CheerTrigger", "_name_hash": fnv1a32("CheerTrigger"), "_type": "kTrigger"},
    ]
    INVALID_PARAM = 65535

    def cond_trigger(param_idx: int) -> dict:
        return {"_parameter_index": param_idx, "_op": "kTriggered", "_float_value": 0.0, "_int_value": 0, "_bool_value": False}

    def cond_bool(param_idx: int, value: bool) -> dict:
        return {"_parameter_index": param_idx, "_op": "kEqual", "_float_value": 0.0, "_int_value": 0, "_bool_value": value}

    def cond_float(param_idx: int, op: str, value: float) -> dict:
        return {"_parameter_index": param_idx, "_op": op, "_float_value": value, "_int_value": 0, "_bool_value": False}

    def tr(src: int, dst: int, conds: list[dict], duration: float, has_exit: bool = False, exit_time: float = 1.0) -> dict:
        return {
            "_from_state": src,
            "_to_state": dst,
            "_conditions": conds,
            "_duration": duration,
            "_has_exit_time": has_exit,
            "_exit_time": exit_time,
        }

    # States: 0=Idle, 1=Locomotion, 2=CrouchIdle, 3=CrouchWalk,
    #         4=JumpStart, 5=JumpLoop, 6=JumpLand, 7=Roll, 8=Cheer
    transitions = [
        # Idle -> JumpStart / Roll / Cheer / Fall / Guard / Locomotion
        tr(0, 4, [cond_trigger(4)], 0.025),
        tr(0, 7, [cond_trigger(5)], 0.06),
        tr(0, 8, [cond_trigger(6)], 0.12),
        tr(0, 5, [cond_bool(1, False), cond_float(2, "kLess", -0.6)], 0.10),
        tr(0, 2, [cond_bool(3, True)], 0.14),
        tr(0, 1, [cond_float(0, "kGreater", 0.20)], 0.10),

        # Locomotion -> JumpStart / Roll / Fall / GuardWalk / Idle
        tr(1, 4, [cond_trigger(4)], 0.025),
        tr(1, 7, [cond_trigger(5)], 0.06),
        tr(1, 5, [cond_bool(1, False), cond_float(2, "kLess", -0.6)], 0.10),
        tr(1, 3, [cond_bool(3, True)], 0.14),
        tr(1, 0, [cond_float(0, "kLess", 0.16)], 0.12),

        # GuardIdle -> Jump / Fall / Idle / GuardWalk
        tr(2, 4, [cond_trigger(4)], 0.025),
        tr(2, 5, [cond_bool(1, False), cond_float(2, "kLess", -0.6)], 0.10),
        tr(2, 0, [cond_bool(3, False)], 0.14),
        tr(2, 3, [cond_float(0, "kGreater", 0.20)], 0.12),

        # GuardWalk -> Jump / Fall / Locomotion / GuardIdle
        tr(3, 4, [cond_trigger(4)], 0.025),
        tr(3, 5, [cond_bool(1, False), cond_float(2, "kLess", -0.6)], 0.10),
        tr(3, 1, [cond_bool(3, False)], 0.14),
        tr(3, 2, [cond_float(0, "kLess", 0.16)], 0.14),

        # JumpStart (0.200s takeoff launch -> tuck) -> JumpLand (early hop) / JumpLoop
        tr(4, 6, [cond_bool(1, True), cond_float(2, "kLessEqual", 0.1)], 0.05, True, 0.55),
        tr(4, 5, [], 0.06, True, 0.85),

        # JumpLoop -> JumpLand
        tr(5, 6, [cond_bool(1, True), cond_float(2, "kLessEqual", 0.1)], 0.06),

        # JumpLand (0.467s @ 1.15x = 0.41s) -> bunny hop / Locomotion / Idle
        tr(6, 4, [cond_trigger(4)], 0.025),
        tr(6, 1, [cond_float(0, "kGreater", 0.35)], 0.10, True, 0.25),
        tr(6, 0, [], 0.14, True, 0.85),

        # Roll / Dash (0.60s @ 1.0x) -> Fall / Locomotion / Idle
        tr(7, 5, [cond_bool(1, False), cond_float(2, "kLess", -0.6)], 0.10),
        tr(7, 1, [cond_float(0, "kGreater", 0.35)], 0.10, True, 0.85),
        tr(7, 0, [], 0.14, True, 0.90),

        # Kick (Cheer) -> cancel on movement / jump / exit time
        tr(8, 4, [cond_trigger(4)], 0.06),
        tr(8, 1, [cond_float(0, "kGreater", 0.35)], 0.10),
        tr(8, 0, [], 0.16, True, 0.92),
    ]

    states = [
        {"_name": "Idle", "_motion": {"_type": "kClip", "_asset": CLIPS["Idle"], "_parameter_index": INVALID_PARAM, "_parameter_y_index": INVALID_PARAM}, "_speed": 1.0, "_loop": True, "_transitions": [0, 1, 2, 3, 4, 5]},
        {"_name": "Locomotion", "_motion": {"_type": "kBlendSpace", "_asset": loco_bs_guid, "_parameter_index": 0, "_parameter_y_index": INVALID_PARAM}, "_speed": 1.0, "_loop": True, "_transitions": [6, 7, 8, 9, 10]},
        {"_name": "CrouchIdle", "_motion": {"_type": "kClip", "_asset": CLIPS["CrouchIdle"], "_parameter_index": INVALID_PARAM, "_parameter_y_index": INVALID_PARAM}, "_speed": 1.0, "_loop": True, "_transitions": [11, 12, 13, 14]},
        {"_name": "CrouchWalk", "_motion": {"_type": "kClip", "_asset": CLIPS["CrouchWalk"], "_parameter_index": INVALID_PARAM, "_parameter_y_index": INVALID_PARAM}, "_speed": 1.0, "_loop": True, "_transitions": [15, 16, 17, 18]},
        {"_name": "JumpStart", "_motion": {"_type": "kClip", "_asset": CLIPS["JumpStart"], "_parameter_index": INVALID_PARAM, "_parameter_y_index": INVALID_PARAM}, "_speed": 1.0, "_loop": False, "_transitions": [19, 20]},
        {"_name": "JumpLoop", "_motion": {"_type": "kClip", "_asset": CLIPS["JumpLoop"], "_parameter_index": INVALID_PARAM, "_parameter_y_index": INVALID_PARAM}, "_speed": 1.0, "_loop": True, "_transitions": [21]},
        {"_name": "JumpLand", "_motion": {"_type": "kClip", "_asset": CLIPS["JumpLand"], "_parameter_index": INVALID_PARAM, "_parameter_y_index": INVALID_PARAM}, "_speed": 1.15, "_loop": False, "_transitions": [22, 23, 24]},
        {"_name": "Roll", "_motion": {"_type": "kClip", "_asset": CLIPS["Roll"], "_parameter_index": INVALID_PARAM, "_parameter_y_index": INVALID_PARAM}, "_speed": 1.0, "_loop": False, "_transitions": [25, 26, 27]},
        {"_name": "Cheer", "_motion": {"_type": "kClip", "_asset": CLIPS["Cheer"], "_parameter_index": INVALID_PARAM, "_parameter_y_index": INVALID_PARAM}, "_speed": 1.0, "_loop": False, "_transitions": [28, 29, 30]},
    ]

    write_json(
        ASSETS / "Animations/ThirdPersonController.alasset",
        {
            "_header": {
                "_format_version": 1,
                "_guid": ctrl_guid,
                "_asset_type": "Ailu::AnimationControllerAsset",
                "_asset_name": "ThirdPersonController",
                "_dependencies": [
                    {"_guid": CLIPS["Idle"], "_type": "kRuntime"},
                    {"_guid": loco_bs_guid, "_type": "kRuntime"},
                    {"_guid": CLIPS["CrouchIdle"], "_type": "kRuntime"},
                    {"_guid": CLIPS["CrouchWalk"], "_type": "kRuntime"},
                    {"_guid": CLIPS["JumpStart"], "_type": "kRuntime"},
                    {"_guid": CLIPS["JumpLoop"], "_type": "kRuntime"},
                    {"_guid": CLIPS["JumpLand"], "_type": "kRuntime"},
                    {"_guid": CLIPS["Roll"], "_type": "kRuntime"},
                    {"_guid": CLIPS["Cheer"], "_type": "kRuntime"},
                ],
            },
            "_parameters": params,
            "_states": states,
            "_transitions": transitions,
            "_any_state_transitions": [],
            "_entry_state": 0,
        },
    )
    return ctrl_guid

def generate_input() -> str:
    input_guid = guid("input/ThirdPersonInput")

    def binding(path: str) -> dict:
        return {
            "_name": "Binding",
            "_control_path": path,
            "_groups": "",
            "_processors": [],
            "_interactions": [],
            "_is_composite": False,
            "_is_part_of_composite": False,
            "_composite_part_name": "",
        }

    def axis1d(name: str, action_id: int, pos: str, neg: str) -> dict:
        return {
            "_name": name,
            "_id": action_id,
            "_action_type": 1,
            "_value_type": 1,
            "_merge_strategy": 0,
            "_bindings": [],
            "_composite_type": "Axis1D",
            "_composite_params": [0, 0, 0, 0],
            "_composite_bindings": [binding(pos), binding(neg)],
        }

    def float_val(name: str, action_id: int, path: str) -> dict:
        return {
            "_name": name,
            "_id": action_id,
            "_action_type": 1,
            "_value_type": 1,
            "_merge_strategy": 0,
            "_bindings": [binding(path)],
            "_composite_type": "",
            "_composite_params": [0, 0, 0, 0],
            "_composite_bindings": [],
        }

    def button(name: str, action_id: int, *paths: str) -> dict:
        return {
            "_name": name,
            "_id": action_id,
            "_action_type": 0,
            "_value_type": 0,
            "_merge_strategy": 0,
            "_bindings": [binding(p) for p in paths],
            "_composite_type": "",
            "_composite_params": [0, 0, 0, 0],
            "_composite_bindings": [],
        }

    write_json(
        ASSETS / "Input/ThirdPersonInput.alasset",
        {
            "_header": {
                "_format_version": 1,
                "_guid": input_guid,
                "_asset_type": "Ailu::InputActionAsset",
                "_asset_name": "ThirdPersonInput",
                "_dependencies": [],
            },
            "_action_maps": [
                {
                    "_name": "GameplayMap",
                    "_id": 0,
                    "_actions": [
                        axis1d("MoveForward", 1, "<Keyboard>/w", "<Keyboard>/s"),
                        axis1d("MoveSide", 2, "<Keyboard>/d", "<Keyboard>/a"),
                        axis1d("LookYaw", 3, "<Keyboard>/right", "<Keyboard>/left"),
                        float_val("LookX", 4, "<Mouse>/delta_x"),
                        float_val("LookY", 5, "<Mouse>/delta_y"),
                        button("Jump", 6, "<Keyboard>/space"),
                        button("Sprint", 7, "<Keyboard>/left_shift"),
                        button("Crouch", 8, "<Keyboard>/c"),
                        button("Roll", 9, "<Keyboard>/q"),
                        button("WalkToggle", 10, "<Keyboard>/v"),
                        button("Cheer", 11, "<Keyboard>/e"),
                        button("Restart", 12, "<Keyboard>/r"),
                        button("Pause", 13, "<Keyboard>/escape"),
                        button("Resume", 14, "<Keyboard>/enter"),
                    ],
                }
            ],
            "_contexts": [
                {
                    "_name": "Gameplay",
                    "_priority": 0,
                    "_consume_input": False,
                    "_block_lower_contexts": False,
                    "_active": False,
                    "_action_map_names": ["GameplayMap"],
                }
            ],
        },
    )
    return input_guid

def generate_hud() -> str:
    hud_guid = guid("ui/ThirdPersonHUD")

    def text_node(name: str, text: str, x: float, y: float, w: float, h: float, size: float, color: list[float]) -> dict:
        return {
            "_has_value": True,
            "_type_name": "Ailu::UI::Text",
            "_visibility": "kVisible",
            "_is_hit_test_visible": False,
            "_guid": guid(f"ui/node/{name}"),
            "_property_visual_override_flags": 0,
            "_slot_obj": {
                "_has_value": True,
                "_type_name": "Ailu::UI::CanvasSlot",
                "_anchor": [0, 0],
                "_position": [x, y],
                "_size_to_content": False,
                "_alignment_h": "kLeft",
                "_alignment_v": "kTop",
                "_use_anchor_layout": False,
                "_margin": [0, 0, 0, 0],
                "_size": [w, h],
                "_name": f"{name}Slot",
                "_id": 0,
                "_hash": 0,
            },
            "_padding": [0, 0, 0, 0],
            "_transition": [0, 0],
            "_rotation": 0,
            "_scale": [1, 1],
            "_opacity": 1,
            "_name": name,
            "_id": 0,
            "_hash": 0,
            "_children": [],
            "_text": text,
            "_font_size": size,
            "_color": color,
            "_horizontal_align": "kLeft",
            "_vertical_align": "kCenter",
            "_style_override": {"_override_mask": 260, "_font_size": size, "_content_color": color},
        }

    def panel_node(name: str, x: float, y: float, w: float, h: float) -> dict:
        return {
            "_has_value": True,
            "_type_name": "Ailu::UI::Border",
            "_name": name,
            "_guid": guid(f"ui/node/{name}"),
            "_visibility": "kVisible",
            "_is_hit_test_visible": False,
            "_slot_obj": {
                "_has_value": True,
                "_type_name": "Ailu::UI::CanvasSlot",
                "_position": [x, y],
                "_size": [w, h],
                "_size_to_content": False,
            },
            "_children": [],
            "_style_override": {
                "_override_mask": 57,
                "_background": {"_type": "kColor", "_tint": [0.03, 0.045, 0.07, 0.88]},
                "_border_width": [0, 0, 0, 0],
                "_corner_radius": [8, 8, 8, 8],
                "_border_color": [0, 0, 0, 0],
            },
        }

    write_json(
        ASSETS / "UI/ThirdPersonHUD.alasset",
        {
            "_header": {
                "_format_version": 1,
                "_guid": hud_guid,
                "_asset_type": "Ailu::WidgetAsset",
                "_asset_name": "ThirdPersonHUD",
                "_dependencies": [],
            },
            "_design_size": [1280, 720],
            "_root": {
                "_has_value": True,
                "_type_name": "Ailu::UI::Canvas",
                "_visibility": "kVisible",
                "_is_hit_test_visible": False,
                "_guid": guid("ui/node/RootCanvas"),
                "_property_visual_override_flags": 0,
                "_slot_obj": {
                    "_has_value": True,
                    "_type_name": "Ailu::UI::CanvasSlot",
                    "_anchor": [0, 0],
                    "_position": [0, 0],
                    "_size_to_content": False,
                    "_alignment_h": "kLeft",
                    "_alignment_v": "kTop",
                    "_use_anchor_layout": False,
                    "_margin": [0, 0, 0, 0],
                    "_size": [1280, 720],
                    "_name": "RootCanvasSlot",
                    "_id": 0,
                    "_hash": 0,
                },
                "_padding": [0, 0, 0, 0],
                "_transition": [0, 0],
                "_rotation": 0,
                "_scale": [1, 1],
                "_opacity": 1,
                "_name": "RootCanvas",
                "_id": 0,
                "_hash": 0,
                "_children": [
                    panel_node("TopPanel", 20, 16, 440, 76),
                    panel_node("BottomPanel", 20, 622, 860, 78),
                    text_node("TitleText", "THIRD PERSON  /  LOCOMOTION GYM", 34, 22, 420, 34, 22, [0.55, 0.85, 1.0, 1.0]),
                    text_node("SubtitleText", "GDQuest Mannequiny (CC-BY 4.0)  •  45-Bone Rig  •  BlendSpace", 34, 56, 420, 26, 13, [0.80, 0.86, 0.94, 1.0]),
                    text_node("StatsText", "IDLE   0.0 m/s   GROUNDED", 34, 628, 820, 32, 22, [0.95, 0.97, 1.0, 1.0]),
                    text_node("StatusText", "WASD move  Mouse/Arrows orbit  Shift sprint  V walk  C combat  Space jump  Q dash  E kick  R reset", 34, 664, 830, 26, 13, [0.82, 0.88, 0.96, 1.0]),
                ],
            },
            "_name": "ThirdPersonHUD",
            "_id": 0,
            "_hash": 0,
        },
    )
    return hud_guid

def generate_script_asset() -> str:
    script_guid = guid("script/ThirdPersonController")
    write_json(
        ASSETS / "Scripts/ThirdPersonController.alasset",
        {
            "_header": {
                "_format_version": 1,
                "_guid": script_guid,
                "_asset_type": "Ailu::ScriptAsset",
                "_asset_name": "ThirdPersonController",
                "_dependencies": [],
            },
            "_file": "ThirdPersonController.lua",
        },
    )
    return script_guid

def quat_from_euler_xyz_deg(rx: float, ry: float, rz: float) -> list[float]:
    hx, hy, hz = math.radians(rx) * 0.5, math.radians(ry) * 0.5, math.radians(rz) * 0.5
    cx, sx = math.cos(hx), math.sin(hx)
    cy, sy = math.cos(hy), math.sin(hy)
    cz, sz = math.cos(hz), math.sin(hz)
    return [
        cy * sx * cz + sy * cx * sz,
        sy * cx * cz - cy * sx * sz,
        cy * cx * sz - sy * sx * cz,
        cy * cx * cz + sy * sx * sz,
    ]

def generate_scene(
    mats: dict[str, str],
    anim_ctrl_guid: str,
    script_guid: str,
    hud_guid: str,
) -> None:
    entities: list[dict] = []
    sibling = 0

    def next_sibling() -> int:
        nonlocal sibling
        sibling += 1
        return sibling

    def base_entity(name: str, pos: list[float], rot: list[float] | None = None, scale: list[float] | None = None,
                    parent_guid: str = "", tag: str = "ThirdPersonGym") -> dict:
        if rot is None:
            rot = [0, 0, 0, 1]
        if scale is None:
            scale = [1, 1, 1]
        return {
            "_entity_guid": guid(f"entity/{name}"),
            "_tag_component": {
                "_name": name,
                "_tag": tag,
                "_layer_mask": 1,
                "_source_scene_guid": "",
                "_source_object_guid": "",
                "_prefab_entity": "",
            },
            "_disabled_components": [],
            "_transform_component": {
                "_position": pos,
                "_rotation": rot,
                "_scale": scale,
            },
            "_hierarchy_component": {
                "_parent_guid": parent_guid,
                "_sibling_index": next_sibling(),
                "_inv_matrix_attach": "1,0,0,0;0,1,0,0;0,0,1,0;0,0,0,1",
                "_enabled": True,
            },
        }

    def static_box(name: str, pos: list[float], scale: list[float], mat_key: str,
                   rot: list[float] | None = None, collide: bool = True) -> None:
        e = base_entity(name, pos, rot, scale)
        e["_static_mesh_component"] = {
            "_mesh_guid": ENGINE_CUBE_GUID,
            "_material_guids": [mats[mat_key]],
        }
        if collide:
            e["_collider_component"] = {
                "_physics_schema_version": 1,
                "_type": "kBox",
                "_is_trigger": False,
                "_center": [0, 0, 0],
                "_param": [0.5, 0.5, 0.5],
                "_friction": 0.85,
                "_restitution": 0.0,
                "_layer": 0,
                "_mask": 4294967295,
            }
        entities.append(e)

    # === 1. Player (CCharacterController3D + AnimatorComponent + ScriptComponent) ===
    player = base_entity("Player", [0.0, 0.0, -4.0], [0, 0, 0, 1], [1, 1, 1], tag="Player")
    player["_character_controller_3d_component"] = {
        "_character_schema_version": 1,
        "_radius": 0.34,
        "_cylinder_half_height": 0.56,
        "_center": [0.0, 0.90, 0.0],
        "_step_height": 0.32,
        "_max_slope_degrees": 46.0,
        "_gravity": 20.0,
        "_max_speed": 8.0,
        "_jump_speed": 7.8,
        "_layer": 0,
        "_mask": 4294967295,
    }
    player["_animator_component"] = {
        "_controller_guid": anim_ctrl_guid,
        "_clip_guid": "",
        "_speed": 1.0,
        "_play_on_awake": True,
        "_root_motion_mode": 0,
    }
    player["_script_component"] = {
        "_script_asset": script_guid,
        "_properties": [],
    }
    entities.append(player)
    player_guid = player["_entity_guid"]

    # VisualRoot uses unit scale (Mannequiny is exact 1.80m tall matching the 1.80m capsule).
    visual_root = base_entity("MannequinVisual", [0, 0, 0], [0, 0, 0, 1], [1.0, 1.0, 1.0], parent_guid=player_guid, tag="PlayerVisual")
    entities.append(visual_root)
    visual_root_guid = visual_root["_entity_guid"]

    for asset_name, _, mesh_guid, mat_key in MANNEQUIN_PARTS:
        part = base_entity(f"{asset_name}Mesh", [0, 0, 0], [0, 0, 0, 1], [1, 1, 1], parent_guid=visual_root_guid, tag="PlayerVisual")
        part["_skeleton_mesh_component"] = {
            "_mesh_guid": mesh_guid,
            "_material_guids": [mats[mat_key]],
            "_anim_clip_guid": "",
        }
        entities.append(part)

    # === 2. Camera ===
    cam = base_entity("Third Person Camera", [0.32, 2.55, -8.2], quat_from_euler_xyz_deg(16.0, 0.0, 0.0), [1, 1, 1], tag="MainCamera")
    cam["_camera_component"] = {
        "_type": "kPerspective",
        "_aspect": 1.7777777910232544,
        "_far_clip": 160,
        "_near_clip": 0.05,
        "_fov_h": 68,
        "_physical_camera_settings": {
            "_sensor_width_mm": 36,
            "_sensor_height_mm": 24,
            "_focal_length_mm": 40,
            "_aperture_f_number": 8,
            "_shutter_seconds": 0.008,
            "_iso": 100,
            "_focus_distance_m": 8,
            "_exposure_compensation_ev": 1.0,
            "_lens_projection_mode": 0,
            "_exposure_mode": 1,
        },
        "_size": 10,
        "_local_forward": [0, 0, 1],
        "_local_up": [0, 1, 0],
        "_projection_offset": [0, 0],
        "_reverse_projection_x": False,
        "_lock_aspect": False,
        "_render_scale": 1,
        "_upsampling_filter": 0,
        "_auto_texture_mip_bias": True,
    }
    entities.append(cam)

    # === 3. Lighting & Sky ===
    sun = base_entity("Sun", [0, 12, 0], [0.36, -0.28, 0.11, 0.883], [1, 1, 1], tag="Lighting")
    sun["_light_component"] = {
        "_type": "kDirectional",
        "_light": {
            "_light_color": [1.0, 0.96, 0.89, 1600],
            "_use_color_temperature": False,
            "_color_temperature_kelvin": 6500,
            "_light_param": [0, 0, 0, 0.265],
            "_is_two_side": False,
            "_intensity": 1600,
            "_intensity_unit": "kLux",
            "_range": 10,
            "_source_radius": 0.05,
            "_angular_radius": 0.265,
            "_spot_inner_angle": 30,
            "_spot_outer_angle": 45,
            "_area_width": 1,
            "_area_height": 1,
            "_area_disc_radius": 0.5,
            "_area_shape": "kRectangle",
        },
        "_light_schema_version": 1,
        "_shadow": {"_is_cast_shadow": True, "_constant_bias": 0, "_slope_bias": 0},
    }
    entities.append(sun)

    sky = base_entity("Sky", [0, 0, 0], [0, 0, 0, 1], [1, 1, 1], tag="Lighting")
    sky["_environment_component"] = {
        "_source": "kProceduralSky",
        "_texture_guid": "",
        "_background_texture_guid": "",
        "_sky_color": [0.42, 0.56, 0.78, 1.0],
        "_ground_color": [0.28, 0.26, 0.24, 1.0],
        "_intensity": 3.0,
        "_rotation": 0,
        "_render_sky": True,
        "_enable_ibl": True,
    }
    entities.append(sky)

    # === 4. Architectural Locomotion Gym ===
    static_box("Floor", [0.0, -0.25, 4.0], [38.0, 0.5, 38.0], "GymFloor")
    static_box("WallNorth", [0.0, 1.75, 23.0], [38.8, 4.0, 0.8], "GymWall")
    static_box("WallSouth", [0.0, 1.75, -15.0], [38.8, 4.0, 0.8], "GymWall")
    static_box("WallWest", [-19.0, 1.75, 4.0], [0.8, 4.0, 38.0], "GymWall")
    static_box("WallEast", [19.0, 1.75, 4.0], [0.8, 4.0, 38.0], "GymWall")

    static_box("SpawnPad", [0.0, 0.015, -4.0], [3.2, 0.03, 3.2], "GymAccent", collide=False)
    static_box("GuideStrip", [0.0, 0.012, 0.5], [0.35, 0.024, 6.2], "GymAccent", collide=False)

    for i in range(10):
        h = 0.20 * (i + 1)
        z = 4.0 + i * 0.48
        static_box(f"StairStep_{i:02d}", [0.0, h * 0.5, z], [4.0, h, 0.50], "GymAccent" if i % 2 == 0 else "GymWall")
    static_box("CentralDeck", [0.0, 1.0, 11.4], [10.0, 2.0, 5.6], "GymWall")
    static_box("DeckRailBack", [0.0, 2.35, 14.0], [10.0, 0.7, 0.3], "GymDark")
    static_box("DeckBeacon", [0.0, 2.35, 11.4], [0.9, 0.7, 0.9], "GymOrange")

    static_box("RampGentle", [-7.5, 0.85, 6.2], [3.4, 0.35, 7.6], "GymAccent", rot=quat_from_euler_xyz_deg(-15.5, 0.0, 0.0))
    static_box("RampSteep", [-13.0, 1.05, 6.8], [3.4, 0.35, 4.6], "GymOrange", rot=quat_from_euler_xyz_deg(-31.0, 0.0, 0.0))
    static_box("RampSteepDeck", [-13.0, 1.05, 11.4], [4.0, 2.1, 4.8], "GymWall")

    static_box("JumpBlock_1", [7.5, 0.35, 3.5], [2.6, 0.7, 2.6], "GymOrange")
    static_box("JumpBlock_2", [7.5, 0.65, 7.2], [2.6, 1.3, 2.6], "GymAccent")
    static_box("JumpBlock_3", [11.2, 0.95, 7.2], [2.8, 1.9, 2.8], "GymOrange")
    static_box("JumpBlock_4", [11.2, 1.25, 11.2], [3.2, 2.5, 3.2], "GymAccent")

    static_box("ArchPillarL", [7.0, 1.4, -4.0], [0.6, 2.8, 1.0], "GymDark")
    static_box("ArchPillarR", [11.4, 1.4, -4.0], [0.6, 2.8, 1.0], "GymDark")
    static_box("ArchBeamLow", [9.2, 2.30, -4.0], [5.0, 0.85, 1.0], "GymOrange")
    static_box("ArchPad", [9.2, 0.015, -4.0], [4.2, 0.03, 5.2], "GymAccent", collide=False)

    for px in (-12.0, -4.0, 4.0, 12.0):
        static_box(f"PillarNorth_{int(px)}", [px, 2.0, 22.2], [0.85, 4.0, 0.85], "GymDark")
        static_box(f"PillarSouth_{int(px)}", [px, 2.0, -14.2], [0.85, 4.0, 0.85], "GymDark")

    static_box("Hurdle_1", [-8.0, 0.35, -3.5], [2.8, 0.7, 0.5], "GymOrange")
    static_box("Hurdle_2", [-8.0, 0.55, -0.2], [2.8, 1.1, 0.5], "GymDark")

    scene_guid = guid("scene/Main")
    write_json(
        ASSETS / "Scenes/Main.almap",
        {
            "_header": {
                "_format_version": 1,
                "_guid": scene_guid,
                "_asset_type": "Ailu::SceneManagement::Scene",
                "_asset_name": "Main",
                "_dependencies": [],
            },
            "_scene_format_version": 4,
            "_entities": entities,
            "_game_ui_asset_guid": hud_guid,
            "_prefab_instances": [],
        },
    )

def generate_configs() -> None:
    asset_entries = []
    docs = sorted(list(ASSETS.rglob("*.alasset")) + list(ASSETS.rglob("*.almap")))
    for path in docs:
        doc = json.loads(path.read_text(encoding="utf-8-sig"))
        header = doc["_header"]
        uri = "project://" + path.relative_to(ASSETS).as_posix()
        asset_entries.append({"guid": header["_guid"], "path": uri, "type": header["_asset_type"]})

    write_json(ROOT / "Config/TemplateAssetDatabase.json", {"assets": asset_entries})

    additional = [
        "engine://Meshs/src_res/cube.alasset",
        "engine://Shaders/hlsl/defered_standard_lit.alasset",
    ]
    for entry in asset_entries:
        if entry["path"] != "project://Scenes/Main.almap":
            additional.append(entry["path"])

    write_json(
        ROOT / "Config/BuildProfiles.json",
        {
            "version": 1,
            "profiles": {
                "windows_development": {
                    "platform": "windows_x64",
                    "configuration": "development",
                    "scenes": ["project://Scenes/Main.almap"],
                    "additionalAssets": additional,
                    "dynamicReferencePolicy": "strict",
                    "shaderPolicy": "strict",
                    "packageFormat": "loose",
                }
            },
        },
    )

def generate_notices() -> None:
    notices = ROOT / "Notices"
    notices.mkdir(parents=True, exist_ok=True)
    for old in ("KINEMIQ-ASSETS.json", "KAYKIT-ASSETS.json", "LICENSE-CC0.txt"):
        p = notices / old
        if p.exists():
            p.unlink()
    mesh_path = ASSETS / "Meshes/Mannequiny.fbx"
    mesh_sha = hashlib.sha256(mesh_path.read_bytes()).hexdigest() if mesh_path.is_file() else ""

    (notices / "README.md").write_text(
        "# Third Person Locomotion Template\n\n"
        "AiluEngine starter template modeled after Unreal Engine's Third Person Template, featuring the open-source GDQuest Mannequiny character.\n\n"
        "## Controls\n"
        "- `WASD`: Move (camera-relative)\n"
        "- `Mouse` / `Left`/`Right` Arrow: Orbit camera\n"
        "- `Shift`: Sprint\n"
        "- `V`: Toggle Walk / Run\n"
        "- `C`: Toggle Combat Stance / Walk\n"
        "- `Space`: Jump (with coyote time, jump buffering, and airborne grace)\n"
        "- `Q`: Dash\n"
        "- `E`: Kick\n"
        "- `R`: Reset to spawn\n"
        "- `Esc` / `Enter`: Pause / Resume mouse lock\n",
        encoding="utf-8",
    )
    (notices / "LICENSE-CC-BY-4.0.txt").write_text(
        "Creative Commons Attribution 4.0 International (CC-BY 4.0)\n"
        "https://creativecommons.org/licenses/by/4.0/\n\n"
        "Character model and base animations sourced from:\n"
        "  - Open 3D Mannequin (mannequiny-0.3.0.glb) by GDQuest and contributors (https://www.gdquest.com/)\n"
        "  - Character modeled by Luciano Munoz\n"
        "  - https://github.com/gdquest-demos/godot-3d-mannequin\n\n"
        "Modifications: split into 3 single-material skinned meshes (Azul/Blanco/Negro), centered horizontally,\n"
        "unit-meter FBX bind-space bake, dash root motion removed for in-place playback, Walk/Sprint/CrouchWalk\n"
        "derived from idle/run/fight_idle for phase-matched BlendSpace locomotion, and air_land trimmed to impact.\n",
        encoding="utf-8",
    )
    (notices / "THIRD-PARTY-ASSETS.md").write_text(
        "# Third-Party Assets\n\n"
        "| Asset | Provider | License | Notes |\n"
        "| --- | --- | --- | --- |\n"
        "| `Assets/Meshes/Mannequiny.fbx` | GDQuest & contributors (Luciano Munoz) | CC-BY 4.0 | 45-bone rig split into `Mannequin_Body`, `Mannequin_Joints`, `Mannequin_Visor` in meter units with Identity bind |\n"
        "| `Assets/Animations/*.alasset` | GDQuest & contributors (Luciano Munoz) | CC-BY 4.0 | 11 native clips exported via Blender 5.0 + AiluEngine `FbxParser` |\n",
        encoding="utf-8",
    )
    write_json(
        notices / "MANNEQUINY-ASSETS.json",
        {
            "provider": "GDQuest and contributors (character by Luciano Munoz)",
            "source_repo": "https://github.com/gdquest-demos/godot-3d-mannequin",
            "source_file": "godot/assets/3d/mannequiny/mannequiny-0.3.0.glb",
            "license": "CC-BY-4.0",
            "distributed_mesh": "Assets/Meshes/Mannequiny.fbx",
            "distributed_mesh_sha256": mesh_sha,
            "skeleton_joints": 45,
            "fps": 30,
            "clips": {
                "Idle": "idle",
                "Walk": "derived(idle, run) phase-matched",
                "Run": "run",
                "Sprint": "derived(run + forward lean) phase-matched",
                "CrouchIdle": "fight_idle",
                "CrouchWalk": "derived(fight_idle, run) phase-matched",
                "JumpStart": "air_jump [0.00..0.67]",
                "JumpLoop": "air_jump [0.67..1.00]",
                "JumpLand": "air_land [0.12..0.52]",
                "Roll": "dash (in-place)",
                "Cheer": "fight_kick",
            },
        },
    )

def main() -> None:
    grid_tex = generate_textures()
    generate_mannequin_mesh_assets()
    mats = {
        "MannequinBody": make_material("MannequinBody", [0.2055, 0.5224, 0.7453, 1.0], roughness=0.405, metallic=0.11),
        "MannequinJoints": make_material("MannequinJoints", [0.86, 0.88, 0.90, 1.0], roughness=0.50, metallic=0.0),
        "MannequinVisor": make_material("MannequinVisor", [0.10, 0.11, 0.13, 1.0], roughness=0.16, metallic=0.30),
        "GymFloor": make_material("GymFloor", [0.92, 0.94, 0.96, 1.0], roughness=0.80, metallic=0.0, albedo_tex=grid_tex),
        "GymWall": make_material("GymWall", [0.80, 0.82, 0.85, 1.0], roughness=0.85, metallic=0.0),
        "GymAccent": make_material("GymAccent", [0.18, 0.45, 0.78, 1.0], roughness=0.52, metallic=0.05),
        "GymOrange": make_material("GymOrange", [0.90, 0.42, 0.12, 1.0], roughness=0.48, metallic=0.05),
        "GymDark": make_material("GymDark", [0.18, 0.20, 0.24, 1.0], roughness=0.68, metallic=0.15),
    }
    anim_ctrl_guid = generate_blendspaces_and_controller()
    generate_input()
    hud_guid = generate_hud()
    script_guid = generate_script_asset()
    generate_scene(mats, anim_ctrl_guid, script_guid, hud_guid)
    generate_configs()
    generate_notices()
    print("Generated GDQuest Mannequiny third-person template successfully!")

if __name__ == "__main__":
    main()
