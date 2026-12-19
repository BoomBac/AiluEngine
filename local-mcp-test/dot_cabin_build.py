from __future__ import annotations

import argparse
import asyncio
import base64
import hashlib
import importlib.metadata
import json
import math
import os
import platform
import sys
import time
import uuid
from datetime import datetime, timezone
from pathlib import Path
from typing import Any

import httpx2
from mcp import ClientSession
from mcp.client.streamable_http import streamable_http_client
from mcp.types import Implementation

kPngSignature = b"\x89PNG\r\n\x1a\n"
kExpectedSceneGuid = "6d8351fd-bba4-4c1e-9b4f-e80a5c299844"
kExpectedScenePath = "project://Scenes/Main.almap"
kExpectedMaterialGuids = {
    "M_Cabin_Wood": "4bde948d-95b0-4c1b-8d66-a961d19d0b7b",
    "M_Cabin_WoodDark": "6fa992f2-dc8a-401c-a31f-269a739825ea",
    "M_Cabin_Roof": "847421db-a0e2-48c0-a399-347b35a94805",
    "M_Cabin_Door": "dd181068-66bd-4de7-972f-eb7a1743d9cc",
    "M_Cabin_Stone": "29146779-7dcc-4904-a801-34f934b54456",
    "M_Cabin_Glass": "b6abf9e8-ca78-4856-9106-12ee92e40394",
    "M_Cabin_WindowWarm": "a49bd152-97cf-47f1-b91d-2d6ac611a84a",
    "M_Cabin_Ground": "5ca91fc5-6f59-4b11-b0c6-fd7c08cb82bf",
}
kRequiredTools = {
    "ailu_get_state",
    "ailu_get_scene_camera",
    "ailu_set_scene_camera",
    "ailu_asset_query",
    "ailu_query_entities",
    "ailu_preview_transaction",
    "ailu_apply_transaction",
    "ailu_capture_snapshot",
}
kMaterialNames = {
    "wood": "M_Cabin_Wood",
    "wood_dark": "M_Cabin_WoodDark",
    "roof": "M_Cabin_Roof",
    "door": "M_Cabin_Door",
    "stone": "M_Cabin_Stone",
    "glass": "M_Cabin_Glass",
    "window_warm": "M_Cabin_WindowWarm",
    "ground": "M_Cabin_Ground",
}
kMeshPaths = {
    "cube": "engine://Meshs/src_res/cube.alasset",
    "cylinder": "engine://Meshs/src_res/cylinder.alasset",
    "sphere": "engine://Meshs/src_res/sphere.alasset",
}
kFallbackMeshGuids = {
    "cube": "d137d2a7-0d2b-40bc-9c76-6d2708923869",
    "cylinder": "0b247b0b-22b8-47e4-b69b-21e2f73133af",
    "sphere": "2ff30e48-6661-479b-a90c-863e606734f6",
}
kHeroCamera = {
    "position": [8.8, 5.8, -10.8],
    "pitch_degrees": 15.0,
    "yaw_degrees": -39.2,
    "fov_degrees": 55.0,
    "snap": True,
}


def expect(condition: bool, message: str) -> None:
    if not condition:
        raise AssertionError(message)


def loadToken() -> str:
    token = os.environ.get("MCP_BEARER_TOKEN", "").strip()
    if len(token.encode("utf-8")) < 32:
        raise RuntimeError("MCP_BEARER_TOKEN must be injected at runtime with at least 32 bytes.")
    return token


def sanitizeValue(value: Any, token: str) -> Any:
    if isinstance(value, str):
        return value.replace(token, "<redacted>")
    if isinstance(value, dict):
        return {str(key): sanitizeValue(item, token) for key, item in value.items()}
    if isinstance(value, list):
        return [sanitizeValue(item, token) for item in value]
    return value


def quatFromEuler(pitch_degrees: float, yaw_degrees: float) -> list[float]:
    p = math.radians(pitch_degrees) / 2.0
    y = math.radians(yaw_degrees) / 2.0
    return [
        math.sin(p) * math.cos(y),
        math.cos(p) * math.sin(y),
        -math.sin(p) * math.sin(y),
        math.cos(p) * math.cos(y),
    ]


def quatAxisAngle(axis: str, degrees: float) -> list[float]:
    half = math.radians(degrees) / 2.0
    s, c = math.sin(half), math.cos(half)
    if axis == "x":
        return [s, 0.0, 0.0, c]
    if axis == "y":
        return [0.0, s, 0.0, c]
    return [0.0, 0.0, s, c]


class CabinBuilder:
    def __init__(self, material_guids: dict[str, str], mesh_guids: dict[str, str]) -> None:
        self._material_guids = material_guids
        self._mesh_guids = mesh_guids
        self._phases: list[tuple[str, list[dict[str, Any]]]] = []
        self._current_ops: list[dict[str, Any]] = []
        self.entities: list[dict[str, Any]] = []

    def beginPhase(self, name: str) -> None:
        self._current_ops = []
        self._phases.append((name, self._current_ops))

    def _materialGuid(self, key: str) -> str:
        name = kMaterialNames.get(key, key)
        expect(name in self._material_guids, f"missing project material: {name}")
        return self._material_guids[name]

    def _meshGuid(self, key: str) -> str:
        expect(key in self._mesh_guids, f"missing engine mesh: {key}")
        return self._mesh_guids[key]

    def addMesh(
        self,
        name: str,
        mesh_key: str,
        material_key: str,
        position: list[float],
        scale: list[float],
        rotation: list[float] | None = None,
    ) -> str:
        entity_guid = str(uuid.uuid4())
        temp_id = f"e{len(self.entities)}"
        full_name = f"Cabin_{name}"
        rotation = rotation or [0.0, 0.0, 0.0, 1.0]
        mesh_guid = self._meshGuid(mesh_key)
        material_guid = self._materialGuid(material_key)
        self._current_ops.extend(
            [
                {
                    "operation": "scene.create_entity",
                    "temporary_id": temp_id,
                    "arguments": {"name": full_name, "requested_guid": entity_guid},
                },
                {
                    "operation": "scene.add_component",
                    "arguments": {"entity_guid": f"${temp_id}", "component_type": "Ailu.ECS.StaticMeshComponent"},
                },
                {
                    "operation": "scene.set_property",
                    "arguments": {
                        "target": {"entity_guid": f"${temp_id}", "component_type": "Ailu.ECS.TransformComponent"},
                        "property_path": "_local_transform._position",
                        "value": [round(float(v), 5) for v in position],
                    },
                },
                {
                    "operation": "scene.set_property",
                    "arguments": {
                        "target": {"entity_guid": f"${temp_id}", "component_type": "Ailu.ECS.TransformComponent"},
                        "property_path": "_local_transform._rotation",
                        "value": [round(float(v), 8) for v in rotation],
                    },
                },
                {
                    "operation": "scene.set_property",
                    "arguments": {
                        "target": {"entity_guid": f"${temp_id}", "component_type": "Ailu.ECS.TransformComponent"},
                        "property_path": "_local_transform._scale",
                        "value": [round(float(v), 5) for v in scale],
                    },
                },
                {
                    "operation": "scene.set_property",
                    "arguments": {
                        "target": {"entity_guid": f"${temp_id}", "component_type": "Ailu.ECS.StaticMeshComponent"},
                        "property_path": "_mesh_guid",
                        "value": mesh_guid,
                    },
                },
                {
                    "operation": "scene.set_property",
                    "arguments": {
                        "target": {"entity_guid": f"${temp_id}", "component_type": "Ailu.ECS.StaticMeshComponent"},
                        "property_path": "_material_guids",
                        "value": [material_guid],
                    },
                },
            ]
        )
        self.entities.append(
            {
                "guid": entity_guid,
                "name": full_name,
                "mesh": mesh_key,
                "material": material_key,
                "position": position,
                "scale": scale,
            }
        )
        return entity_guid

    def addBox(
        self,
        name: str,
        center: list[float],
        size: list[float],
        material_key: str,
        rotation: list[float] | None = None,
    ) -> str:
        return self.addMesh(name, "cube", material_key, center, size, rotation)

    def addCylinder(
        self,
        name: str,
        center: list[float],
        size: list[float],
        material_key: str,
        rotation: list[float] | None = None,
    ) -> str:
        return self.addMesh(name, "cylinder", material_key, center, size, rotation)

    def addSphere(
        self,
        name: str,
        center: list[float],
        diameter: float,
        material_key: str,
    ) -> str:
        return self.addMesh(name, "sphere", material_key, center, [diameter, diameter, diameter])

    def addEntityWithComponent(
        self,
        name: str,
        component_type: str,
        properties: list[tuple[str, Any]],
        rotation: list[float] | None = None,
        position: list[float] | None = None,
    ) -> str:
        entity_guid = str(uuid.uuid4())
        temp_id = f"e{len(self.entities)}"
        full_name = f"Cabin_{name}"
        self._current_ops.append(
            {
                "operation": "scene.create_entity",
                "temporary_id": temp_id,
                "arguments": {"name": full_name, "requested_guid": entity_guid},
            }
        )
        self._current_ops.append(
            {
                "operation": "scene.add_component",
                "arguments": {"entity_guid": f"${temp_id}", "component_type": component_type},
            }
        )
        if position is not None:
            self._current_ops.append(
                {
                    "operation": "scene.set_property",
                    "arguments": {
                        "target": {"entity_guid": f"${temp_id}", "component_type": "Ailu.ECS.TransformComponent"},
                        "property_path": "_local_transform._position",
                        "value": [round(float(v), 5) for v in position],
                    },
                }
            )
        if rotation is not None:
            self._current_ops.append(
                {
                    "operation": "scene.set_property",
                    "arguments": {
                        "target": {"entity_guid": f"${temp_id}", "component_type": "Ailu.ECS.TransformComponent"},
                        "property_path": "_local_transform._rotation",
                        "value": [round(float(v), 8) for v in rotation],
                    },
                }
            )
        for property_path, value in properties:
            self._current_ops.append(
                {
                    "operation": "scene.set_property",
                    "arguments": {
                        "target": {"entity_guid": f"${temp_id}", "component_type": component_type},
                        "property_path": property_path,
                        "value": value,
                    },
                }
            )
        self.entities.append({"guid": entity_guid, "name": full_name, "component": component_type})
        return entity_guid

    def phases(self) -> list[tuple[str, list[dict[str, Any]]]]:
        return self._phases


def buildCabinPlan(material_guids: dict[str, str], mesh_guids: dict[str, str]) -> CabinBuilder:
    builder = CabinBuilder(material_guids, mesh_guids)

    # Material palette:
    # wood = main wall planks, wood_dark = beams/trim, roof = shingles,
    # door = door wood, stone = foundation/chimney/steps, warm/glass = windows.
    builder.beginPhase("ground_foundation")
    builder.addBox("Ground", [0.0, -0.17, 0.0], [30.0, 0.30, 30.0], "ground")
    builder.addBox("StoneFoundation", [0.0, 0.11, 0.0], [8.8, 0.26, 6.8], "stone")
    builder.addBox("WoodDeck", [0.0, 0.28, 0.0], [8.4, 0.08, 6.4], "wood")
    builder.addBox("FrontPathStep1", [0.0, 0.04, -6.15], [1.8, 0.08, 0.60], "stone")
    builder.addBox("FrontPathStep2", [0.0, 0.005, -7.05], [1.5, 0.07, 0.55], "stone")
    builder.addBox("FrontPathStep3", [0.35, 0.005, -7.90], [1.25, 0.07, 0.50], "stone")

    builder.beginPhase("walls_and_gables")
    # Outer footprint: x in [-3.6, 3.6], z in [-2.8, 2.8], wall height 2.8 from y=0.32.
    builder.addBox("WallLeft", [-3.48, 1.72, 0.0], [0.24, 2.80, 5.60], "wood")
    builder.addBox("WallRight", [3.48, 1.72, 0.0], [0.24, 2.80, 5.60], "wood")
    builder.addBox("WallBack", [0.0, 1.72, 2.68], [7.20, 2.80, 0.24], "wood")
    front_z = -2.68
    # Row A: below front windows, left and right of door opening.
    builder.addBox("FrontWallLowLeft", [-2.125, 0.87, front_z], [2.95, 1.10, 0.24], "wood")
    builder.addBox("FrontWallLowRight", [2.125, 0.87, front_z], [2.95, 1.10, 0.24], "wood")
    # Row B: middle band with two window openings and the door opening.
    builder.addBox("FrontWallMidLeftOuter", [-3.10, 1.96, front_z], [1.00, 1.08, 0.24], "wood")
    builder.addBox("FrontWallMidLeftDoor", [-1.025, 1.96, front_z], [0.75, 1.08, 0.24], "wood")
    builder.addBox("FrontWallMidRightDoor", [1.025, 1.96, front_z], [0.75, 1.08, 0.24], "wood")
    builder.addBox("FrontWallMidRightOuter", [3.10, 1.96, front_z], [1.00, 1.08, 0.24], "wood")
    # Row C: header above windows and door.
    builder.addBox("FrontWallHeader", [0.0, 2.81, front_z], [7.20, 0.62, 0.24], "wood")
    # Stepped wooden gables at front/back; covered by the roof planes.
    gable_tiers = [
        (3.46, 0.68, 5.20),
        (4.12, 0.64, 3.60),
        (4.70, 0.52, 2.20),
        (5.18, 0.44, 0.80),
    ]
    for index, (center_y, height, width) in enumerate(gable_tiers, start=1):
        builder.addBox(f"GableFront{index}", [0.0, center_y, front_z], [width, height, 0.24], "wood")
        builder.addBox(f"GableBack{index}", [0.0, center_y, 2.68], [width, height, 0.24], "wood")

    builder.beginPhase("roof_and_chimney")
    # Double-pitch roof with ridge along Z. Span 8.0 m, pitch 30 degrees.
    roof_angle = 30.0
    roof_length = 4.0 / math.cos(math.radians(roof_angle))
    roof_center_y = 3.10 + 4.0 * math.tan(math.radians(roof_angle)) / 2.0
    builder.addBox(
        "RoofLeft",
        [-2.0, roof_center_y, 0.0],
        [roof_length, 0.18, 6.6],
        "roof",
        quatAxisAngle("z", roof_angle),
    )
    builder.addBox(
        "RoofRight",
        [2.0, roof_center_y, 0.0],
        [roof_length, 0.18, 6.6],
        "roof",
        quatAxisAngle("z", -roof_angle),
    )
    builder.addBox("RoofRidgeCap", [0.0, 5.43, 0.0], [0.38, 0.18, 6.7], "wood_dark")
    builder.addBox("RoofFasciaLeft", [-3.93, 3.03, 0.0], [0.16, 0.26, 6.65], "wood_dark")
    builder.addBox("RoofFasciaRight", [3.93, 3.03, 0.0], [0.16, 0.26, 6.65], "wood_dark")
    builder.addBox("ChimneyStone", [2.25, 4.95, 1.58], [0.90, 2.90, 0.90], "stone")
    builder.addBox("ChimneyCap", [2.25, 6.50, 1.58], [1.08, 0.20, 1.08], "stone")
    builder.addBox("ChimneyTop", [2.25, 6.63, 1.58], [0.72, 0.08, 0.72], "wood_dark")

    builder.beginPhase("porch")
    builder.addBox("PorchDeck", [0.0, 0.28, -4.00], [4.80, 0.08, 2.40], "wood")
    builder.addBox("PorchStepLow", [0.0, 0.04, -5.38], [2.30, 0.08, 0.45], "stone")
    builder.addBox("PorchStepHigh", [0.0, 0.12, -5.14], [2.30, 0.16, 0.36], "stone")
    builder.addCylinder("PorchPostLeftFront", [-2.15, 1.70, -5.05], [0.18, 2.80, 0.18], "wood_dark")
    builder.addCylinder("PorchPostRightFront", [2.15, 1.70, -5.05], [0.18, 2.80, 0.18], "wood_dark")
    builder.addCylinder("PorchPostLeftBack", [-2.15, 1.70, -3.08], [0.18, 2.80, 0.18], "wood_dark")
    builder.addCylinder("PorchPostRightBack", [2.15, 1.70, -3.08], [0.18, 2.80, 0.18], "wood_dark")
    builder.addBox("PorchFrontBeam", [0.0, 3.04, -5.05], [4.65, 0.16, 0.20], "wood_dark")
    builder.addBox("PorchLeftBeam", [-2.15, 3.04, -4.05], [0.20, 0.16, 2.20], "wood_dark")
    builder.addBox("PorchRightBeam", [2.15, 3.04, -4.05], [0.20, 0.16, 2.20], "wood_dark")
    builder.addBox("PorchRoof", [0.0, 3.20, -4.00], [5.25, 0.16, 2.95], "roof")
    builder.addBox("PorchRoofFascia", [0.0, 3.20, -5.49], [5.30, 0.22, 0.12], "wood_dark")
    # Side railings.
    for side_name, x in (("Left", -2.28), ("Right", 2.28)):
        builder.addBox(f"PorchRail{side_name}Top", [x, 1.03, -4.05], [0.11, 0.11, 2.10], "wood_dark")
        for idx, z in enumerate((-4.90, -4.35, -3.80, -3.25), start=1):
            builder.addBox(f"PorchRail{side_name}Baluster{idx}", [x, 0.68, z], [0.075, 0.72, 0.075], "wood_dark")
    # Front railings beside the steps.
    for side_name, sign in (("Left", -1.0), ("Right", 1.0)):
        x = sign * 1.78
        builder.addBox(f"PorchFrontRail{side_name}", [x, 1.03, -5.05], [1.05, 0.11, 0.11], "wood_dark")
        for idx, dx in enumerate((-2.18, -1.74, -1.30), start=1):
            builder.addBox(f"PorchFrontRail{side_name}Baluster{idx}", [dx, 0.68, -5.05], [0.075, 0.72, 0.075], "wood_dark")

    builder.beginPhase("door_and_windows")
    # Front door slab, frame and knob.
    builder.addBox("FrontDoorSlab", [0.0, 1.37, -2.78], [1.16, 2.02, 0.06], "door")
    builder.addBox("FrontDoorFrameLeft", [-0.72, 1.45, -2.84], [0.14, 2.25, 0.16], "wood_dark")
    builder.addBox("FrontDoorFrameRight", [0.72, 1.45, -2.84], [0.14, 2.25, 0.16], "wood_dark")
    builder.addBox("FrontDoorFrameTop", [0.0, 2.55, -2.84], [1.58, 0.16, 0.16], "wood_dark")
    builder.addBox("FrontDoorStep", [0.0, 0.36, -2.78], [1.50, 0.08, 0.25], "stone")
    builder.addSphere("FrontDoorKnob", [0.40, 1.36, -2.84], 0.085, "wood_dark")

    def addFrontWindow(name: str, center_x: float, material_key: str) -> None:
        builder.addBox(f"FrontWindow{name}Panel", [center_x, 1.96, -2.76], [1.12, 1.00, 0.05], material_key)
        builder.addBox(f"FrontWindow{name}FrameTop", [center_x, 2.53, -2.85], [1.36, 0.10, 0.14], "wood_dark")
        builder.addBox(f"FrontWindow{name}FrameBottom", [center_x, 1.39, -2.85], [1.36, 0.10, 0.14], "wood_dark")
        builder.addBox(f"FrontWindow{name}FrameLeft", [center_x - 0.65, 1.96, -2.85], [0.10, 1.24, 0.14], "wood_dark")
        builder.addBox(f"FrontWindow{name}FrameRight", [center_x + 0.65, 1.96, -2.85], [0.10, 1.24, 0.14], "wood_dark")
        builder.addBox(f"FrontWindow{name}MullionV", [center_x, 1.96, -2.86], [0.06, 1.00, 0.10], "wood_dark")
        builder.addBox(f"FrontWindow{name}MullionH", [center_x, 1.96, -2.86], [1.12, 0.06, 0.10], "wood_dark")

    addFrontWindow("Left", -2.0, "window_warm")
    addFrontWindow("Right", 2.0, "window_warm")

    def addSideWindow(name: str, side: float) -> None:
        x_panel = side * 3.63
        x_frame = side * 3.67
        builder.addBox(f"SideWindow{name}Panel", [x_panel, 1.96, 0.0], [0.05, 1.10, 1.30], "glass")
        builder.addBox(f"SideWindow{name}FrameTop", [x_frame, 2.53, 0.0], [0.14, 0.10, 1.54], "wood_dark")
        builder.addBox(f"SideWindow{name}FrameBottom", [x_frame, 1.39, 0.0], [0.14, 0.10, 1.54], "wood_dark")
        builder.addBox(f"SideWindow{name}FrameFront", [x_frame, 1.96, -0.72], [0.14, 1.24, 0.10], "wood_dark")
        builder.addBox(f"SideWindow{name}FrameBack", [x_frame, 1.96, 0.72], [0.14, 1.24, 0.10], "wood_dark")
        builder.addBox(f"SideWindow{name}MullionV", [side * 3.70, 1.96, 0.0], [0.10, 1.10, 0.06], "wood_dark")
        builder.addBox(f"SideWindow{name}MullionH", [side * 3.70, 1.96, 0.0], [0.10, 0.06, 1.30], "wood_dark")

    addSideWindow("Left", -1.0)
    addSideWindow("Right", 1.0)

    # Back window.
    builder.addBox("BackWindowPanel", [0.0, 1.96, 2.76], [1.40, 1.10, 0.05], "window_warm")
    builder.addBox("BackWindowFrameTop", [0.0, 2.55, 2.85], [1.64, 0.10, 0.14], "wood_dark")
    builder.addBox("BackWindowFrameBottom", [0.0, 1.37, 2.85], [1.64, 0.10, 0.14], "wood_dark")
    builder.addBox("BackWindowFrameLeft", [-0.77, 1.96, 2.85], [0.10, 1.26, 0.14], "wood_dark")
    builder.addBox("BackWindowFrameRight", [0.77, 1.96, 2.85], [0.10, 1.26, 0.14], "wood_dark")
    builder.addBox("BackWindowMullionV", [0.0, 1.96, 2.86], [0.06, 1.10, 0.10], "wood_dark")
    builder.addBox("BackWindowMullionH", [0.0, 1.96, 2.86], [1.40, 0.06, 0.10], "wood_dark")

    # Small yard details: two bushes, two rocks, warm porch lantern post.
    builder.addSphere("BushLeft", [-4.8, 0.38, -4.3], 1.0, "ground")
    builder.addSphere("BushRight", [4.9, 0.46, -3.8], 1.15, "ground")
    builder.addBox("YardRockLeft", [-4.5, 0.12, -1.8], [0.55, 0.28, 0.45], "stone", quatAxisAngle("y", 20.0))
    builder.addBox("YardRockRight", [4.7, 0.10, -5.9], [0.45, 0.22, 0.38], "stone", quatAxisAngle("y", -15.0))

    builder.beginPhase("lights_camera")
    builder.addEntityWithComponent(
        "SunKey",
        "Ailu.ECS.LightComponent",
        [
            ("_type", "kDirectional"),
            ("_light._intensity_unit", "kUnitlessLegacy"),
            ("_light._intensity", 2.4),
            ("_light._light_color", [1.0, 0.90, 0.76, 1.0]),
            ("_shadow._is_cast_shadow", True),
        ],
        quatFromEuler(35.0, -45.0),
    )
    builder.addEntityWithComponent(
        "SkyFillLight",
        "Ailu.ECS.LightComponent",
        [
            ("_type", "kDirectional"),
            ("_light._intensity_unit", "kUnitlessLegacy"),
            ("_light._intensity", 1.0),
            ("_light._light_color", [0.72, 0.82, 1.0, 1.0]),
            ("_shadow._is_cast_shadow", False),
        ],
        quatFromEuler(20.0, 140.0),
    )
    builder.addEntityWithComponent(
        "InteriorWarmLight",
        "Ailu.ECS.LightComponent",
        [
            ("_type", "kPoint"),
            ("_light._intensity_unit", "kUnitlessLegacy"),
            ("_light._intensity", 2.5),
            ("_light._light_color", [1.0, 0.64, 0.32, 1.0]),
            ("_light._range", 7.0),
        ],
        position=[0.0, 2.25, 0.0],
    )
    builder.addEntityWithComponent(
        "PorchWarmLight",
        "Ailu.ECS.LightComponent",
        [
            ("_type", "kPoint"),
            ("_light._intensity_unit", "kUnitlessLegacy"),
            ("_light._intensity", 1.2),
            ("_light._light_color", [1.0, 0.66, 0.34, 1.0]),
            ("_light._range", 5.0),
        ],
        position=[0.0, 2.45, -4.0],
    )
    builder.addEntityWithComponent(
        "ProceduralSky",
        "Ailu.ECS.EnvironmentComponent",
        [
            ("_source", "kProceduralSky"),
            ("_intensity", 1.25),
            ("_enable_ibl", True),
            ("_render_sky", True),
        ],
    )
    camera_guid = builder.addEntityWithComponent(
        "MainCamera",
        "Ailu.ECS.CCamera",
        [
            ("_camera._anti_aliasing", 2),
            ("_camera._fov_h", 55.0),
            ("physical_settings.focus_distance_m", 12.0),
            ("physical_settings.exposure_mode", "kLegacyManual"),
        ],
        quatFromEuler(kHeroCamera["pitch_degrees"], kHeroCamera["yaw_degrees"]),
        position=kHeroCamera["position"],
    )
    camera_temp_id = next(f"e{index}" for index, entry in enumerate(builder.entities) if entry["guid"] == camera_guid)
    builder._current_ops.append(
        {
            "operation": "scene.set_property",
            "arguments": {
                "target": {"entity_guid": f"${camera_temp_id}", "component_type": "Ailu.ECS.TagComponent"},
                "property_path": "_tag",
                "value": "MainCamera",
            },
        }
    )
    return builder


async def callTool(session: ClientSession, name: str, arguments: dict[str, Any] | None = None) -> tuple[Any, float]:
    started = time.perf_counter()
    result = await session.call_tool(name, arguments or {})
    return result, round((time.perf_counter() - started) * 1000.0, 3)


def structured(result: Any, name: str) -> dict[str, Any]:
    expect(not result.is_error, f"{name} returned isError: {result.content!r}")
    expect(isinstance(result.structured_content, dict), f"{name} did not return structuredContent")
    return result.structured_content


def errorPayload(result: Any, name: str) -> dict[str, Any]:
    expect(result.is_error, f"{name} should have failed")
    return result.structured_content if isinstance(result.structured_content, dict) else {}


async def queryAllEntities(session: ClientSession) -> list[dict[str, Any]]:
    items: list[dict[str, Any]] = []
    offset = 0
    while True:
        result, _ = await callTool(session, "ailu_query_entities", {"offset": offset, "limit": 100})
        payload = structured(result, "ailu_query_entities")
        page = payload.get("items", [])
        expect(isinstance(page, list), "query_entities items must be a list")
        items.extend(page)
        if not payload.get("has_more"):
            break
        offset += len(page)
        expect(len(page) > 0, "query_entities pagination made no progress")
        expect(offset <= 5000, "query_entities exceeded expected project entity budget")
    return items


def extractImage(result: Any, name: str) -> tuple[bytes, dict[str, Any]]:
    expect(not result.is_error, f"{name} failed: {result.content!r}")
    image_blocks = [block for block in result.content if getattr(block, "type", None) == "image"]
    expect(len(image_blocks) == 1, f"{name} should return one image content block")
    block = image_blocks[0]
    expect(getattr(block, "mime_type", None) == "image/png", f"{name} image MIME is not image/png")
    image_bytes = base64.b64decode(block.data, validate=True)
    expect(image_bytes.startswith(kPngSignature), f"{name} content is not PNG")
    text_blocks = [item for item in result.content if getattr(item, "type", None) == "text"]
    expect(len(text_blocks) >= 1, f"{name} missing metadata text block")
    metadata = json.loads(text_blocks[0].text)
    expect(isinstance(metadata, dict), f"{name} metadata is not JSON object")
    expect(metadata.get("byte_size") == len(image_bytes), f"{name} byte_size mismatch")
    expect(metadata.get("png_sha256") == hashlib.sha256(image_bytes).hexdigest(), f"{name} png_sha256 mismatch")
    return image_bytes, metadata


async def runBuild(endpoint: str, token: str, preview_dir: Path | None) -> dict[str, Any]:
    report: dict[str, Any] = {
        "test": "Dot Cabin deterministic MCP build",
        "timestamp_utc": datetime.now(timezone.utc).isoformat(),
        "environment": {
            "os": platform.platform(),
            "python_version": platform.python_version(),
            "mcp_sdk_version": importlib.metadata.version("mcp"),
        },
        "endpoint": endpoint,
        "results": {},
        "status": "FAIL",
    }
    headers = {"Authorization": f"Bearer {token}"}
    started_at = time.perf_counter()
    async with httpx2.AsyncClient(headers=headers, timeout=httpx2.Timeout(90.0)) as client:
        async with streamable_http_client(endpoint, http_client=client) as (read_stream, write_stream):
            async with ClientSession(read_stream, write_stream, client_info=Implementation(name="dot-cabin-build", version="0.1.0")) as session:
                init_result = await session.initialize()
                expect(init_result.server_info.name == "Local MCP Test", "unexpected server name")
                tools_result = await session.list_tools()
                tool_names = {tool.name for tool in tools_result.tools}
                expect(kRequiredTools.issubset(tool_names), f"missing tools: {sorted(kRequiredTools - tool_names)}")
                report["results"]["tools"] = {"total": len(tool_names)}
                print("[PASS] initialize + tools/list", file=sys.stderr)

                state_result, _ = await callTool(session, "ailu_get_state")
                state = structured(state_result, "ailu_get_state")
                scene_guid = str(state.get("scene_guid", ""))
                revision = int(state.get("scene_revision", 0))
                expect(scene_guid and revision > 0, f"unexpected scene state: {state}")
                expect(state.get("editor_mode") == "edit", f"CabinProject must be in Edit mode: {state.get('editor_mode')}")
                expect(scene_guid == kExpectedSceneGuid, f"project identity mismatch: active scene GUID is {scene_guid}, expected CabinProject scene {kExpectedSceneGuid}")
                expect(state.get("scene_name") == "Main", f"project identity mismatch: active scene name is {state.get('scene_name')}, expected Main")
                expect(state.get("scene_has_unsaved_edits") is False, "CabinProject scene has unsaved edits before the first write; refusing to build")
                expect(int(state.get("entity_count", -1)) == 0, f"CabinProject scene must be empty before the first write; state reports {state.get('entity_count')} entities")

                scene_assets_result, _ = await callTool(session, "ailu_asset_query", {"path_prefix": "project://Scenes", "limit": 50})
                scene_assets = structured(scene_assets_result, "ailu_asset_query scenes")
                scene_items = [item for item in scene_assets.get("items", []) if item.get("path") == kExpectedScenePath]
                expect(len(scene_items) == 1, f"project identity mismatch: expected exactly one {kExpectedScenePath} scene asset")
                expect(scene_items[0].get("asset_guid") == kExpectedSceneGuid, f"project identity mismatch: {kExpectedScenePath} GUID is {scene_items[0].get('asset_guid')}")
                expect(scene_items[0].get("type") == "Ailu.SceneAssetDocument", f"unexpected scene asset type: {scene_items[0].get('type')}")

                existing_items = await queryAllEntities(session)
                existing_names = [str(item.get("name", "")) for item in existing_items]
                expect(len(existing_items) == 0, f"scene must be empty before the first write; found {len(existing_items)} entities: {existing_names[:8]}")
                report["results"]["initial_state"] = {"scene_guid": scene_guid, "scene_revision": revision, "entity_count": len(existing_names)}
                report["results"]["identity_check"] = {
                    "project": "CabinProject",
                    "scene_path": kExpectedScenePath,
                    "scene_guid": scene_guid,
                }

                material_result, _ = await callTool(session, "ailu_asset_query", {"path_prefix": "project://Materials", "limit": 50})
                material_data = structured(material_result, "ailu_asset_query materials")
                material_guids = {str(item.get("name")): str(item.get("asset_guid")) for item in material_data.get("items", [])}
                expect(set(material_guids) == set(kExpectedMaterialGuids), f"project identity mismatch: material set is {sorted(material_guids)}")
                for material_name, expected_guid in kExpectedMaterialGuids.items():
                    expect(material_guids.get(material_name) == expected_guid, f"project identity mismatch for {material_name}: {material_guids.get(material_name)} != {expected_guid}")
                mesh_result, _ = await callTool(session, "ailu_asset_query", {"path_prefix": "engine://Meshs/src_res/", "limit": 50})
                mesh_data = structured(mesh_result, "ailu_asset_query meshes") if not mesh_result.is_error else {"items": []}
                path_to_guid = {str(item.get("path")): str(item.get("asset_guid")) for item in mesh_data.get("items", [])}
                mesh_guids = {key: path_to_guid.get(path, kFallbackMeshGuids[key]) for key, path in kMeshPaths.items()}
                report["results"]["assets"] = {"materials": sorted(material_guids[value] for value in kMaterialNames.values()), "meshes": mesh_guids}

                camera_result, _ = await callTool(session, "ailu_get_scene_camera")
                original_camera = structured(camera_result, "ailu_get_scene_camera")
                restore_args = {
                    "position": original_camera.get("position"),
                    "pitch_degrees": original_camera.get("pitch_degrees"),
                    "yaw_degrees": original_camera.get("yaw_degrees"),
                    "fov_degrees": original_camera.get("fov_degrees"),
                    "projection_type": original_camera.get("projection_type"),
                    "orthographic_size": original_camera.get("orthographic_size"),
                    "snap": True,
                }
                restore_args = {key: value for key, value in restore_args.items() if value is not None}
                camera_tool = await callTool(session, "ailu_set_scene_camera", kHeroCamera)
                structured(camera_tool[0], "ailu_set_scene_camera hero")
                report["results"]["hero_camera"] = kHeroCamera
                await asyncio.sleep(0.3)
                before_result, before_ms = await callTool(session, "ailu_capture_snapshot", {"view_kind": "scene", "width": 640, "height": 360, "max_bytes": 1048576})
                before_bytes, before_meta = extractImage(before_result, "baseline capture")
                if preview_dir is not None:
                    preview_dir.mkdir(parents=True, exist_ok=True)
                    (preview_dir / "cabin-before.png").write_bytes(before_bytes)
                print(f"[PASS] baseline capture bytes={len(before_bytes)} ms={before_ms}", file=sys.stderr)

                builder = buildCabinPlan(material_guids, mesh_guids)
                phase_reports: list[dict[str, Any]] = []
                plan_entities = list(builder.entities)
                build_error: Exception | None = None
                successful_phases: list[str] = []
                try:
                    for phase_name, operations in builder.phases():
                        if not operations:
                            continue
                        revision_result, _ = await callTool(session, "ailu_get_state")
                        revision_state = structured(revision_result, "ailu_get_state before phase")
                        current_guid = str(revision_state.get("scene_guid", ""))
                        current_revision = int(revision_state.get("scene_revision", 0))
                        expect(current_guid == scene_guid, "active scene changed during build")
                        preview_result, preview_ms = await callTool(session, "ailu_preview_transaction", {"operations": operations})
                        preview_payload = structured(preview_result, "ailu_preview_transaction")
                        # Bridge returns preview payload without an explicit valid flag; success + operation list is enough.
                        expect(isinstance(preview_payload.get("operations"), list), "preview did not return operation summary")
                        apply_result, apply_ms = await callTool(
                            session,
                            "ailu_apply_transaction",
                            {"expected_scene_guid": scene_guid, "expected_scene_revision": current_revision, "operations": operations},
                        )
                        applied = structured(apply_result, "ailu_apply_transaction " + phase_name)
                        revision = int(applied.get("scene_revision", current_revision))
                        phase_entity_count = sum(1 for op in operations if op["operation"] == "scene.create_entity")
                        phase_reports.append(
                            {
                                "phase": phase_name,
                                "operations": len(operations),
                                "entities": phase_entity_count,
                                "preview_ms": preview_ms,
                                "apply_ms": apply_ms,
                                "scene_revision": revision,
                            }
                        )
                        successful_phases.append(phase_name)
                        print(
                            f"[PASS] phase {phase_name}: {len(operations)} ops, {phase_entity_count} entities, apply_ms={apply_ms}, revision={revision}",
                            file=sys.stderr,
                        )
                except Exception as exc:
                    build_error = exc
                    try:
                        await callTool(session, "ailu_set_scene_camera", restore_args)
                    except Exception:
                        pass
                    raise
                finally:
                    report["results"]["phases"] = phase_reports
                    report["results"]["successful_phases"] = successful_phases
                    report["results"]["planned_entities"] = len(plan_entities)

                await asyncio.sleep(0.3)
                after_result, after_ms = await callTool(session, "ailu_capture_snapshot", {"view_kind": "scene", "width": 640, "height": 360, "max_bytes": 1048576})
                after_bytes, after_meta = extractImage(after_result, "final capture")
                if preview_dir is not None:
                    (preview_dir / "cabin-after.png").write_bytes(after_bytes)
                expect(before_meta["png_sha256"] != after_meta["png_sha256"], "before/after capture hashes are identical")
                expect(len(after_bytes) > 10000, "final screenshot is unexpectedly small")
                final_state_result, _ = await callTool(session, "ailu_get_state")
                final_state = structured(final_state_result, "ailu_get_state final")
                final_items = await queryAllEntities(session)
                cabin_names = [str(item.get("name")) for item in final_items if str(item.get("name", "")).startswith("Cabin_")]
                expect(len(cabin_names) >= len(plan_entities), f"expected at least {len(plan_entities)} Cabin_* entities, found {len(cabin_names)}")
                report["results"]["before_after"] = {
                    "before_ms": before_ms,
                    "after_ms": after_ms,
                    "before_bytes": len(before_bytes),
                    "after_bytes": len(after_bytes),
                    "before_sha256": before_meta["png_sha256"],
                    "after_sha256": after_meta["png_sha256"],
                    "after_render_frame": after_meta.get("render_frame"),
                }
                report["results"]["final_state"] = {
                    "scene_guid": final_state.get("scene_guid"),
                    "scene_revision": final_state.get("scene_revision"),
                    "entity_count": final_state.get("entity_count"),
                    "cabin_entity_count": len(cabin_names),
                    "scene_saved": False,
                }
                report["results"]["camera_note"] = "SceneView camera left at hero view for local inspection; original pose captured in memory only."
                report_text = json.dumps(sanitizeValue(report, token), ensure_ascii=True)
                expect(token not in report_text and "\\\\.\\pipe\\" not in report_text, "sensitive data leaked into report")
                report["results"]["no_credential_or_path_leak"] = True
                print(f"[PASS] final capture bytes={len(after_bytes)} entities={len(cabin_names)}", file=sys.stderr)

    report["elapsed_ms"] = round((time.perf_counter() - started_at) * 1000.0, 3)
    report["status"] = "PASS"
    return report


def describeException(exc: BaseException) -> str:
    if isinstance(exc, BaseExceptionGroup):
        parts = [describeException(inner) for inner in exc.exceptions]
        return "; ".join(parts) if parts else str(exc)
    return f"{type(exc).__name__}: {exc}"


def main() -> int:
    parser = argparse.ArgumentParser(description="Deterministic MCP builder for the dedicated AiluEngine cabin project.")
    parser.add_argument("--url", default=os.environ.get("MCP_ENDPOINT", ""))
    parser.add_argument("--preview-dir", default="")
    args = parser.parse_args()
    try:
        token = loadToken()
        endpoint = args.url or os.environ.get("MCP_ENDPOINT", "").strip()
        if not endpoint:
            raise RuntimeError("Missing --url or MCP_ENDPOINT")
        preview_dir = Path(args.preview_dir).resolve() if args.preview_dir else None
        report = asyncio.run(runBuild(endpoint, token, preview_dir))
        print(json.dumps(report, ensure_ascii=True, separators=(",", ":")))
        return 0
    except Exception as exc:
        message = describeException(exc)
        try:
            token = os.environ.get("MCP_BEARER_TOKEN", "").strip()
            if token:
                message = message.replace(token, "<redacted>")
        except Exception:
            pass
        print(json.dumps({"test": "Dot Cabin deterministic MCP build", "status": "FAIL", "error": message}, ensure_ascii=True), file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
