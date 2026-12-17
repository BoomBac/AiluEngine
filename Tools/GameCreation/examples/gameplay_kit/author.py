"""Author two independent 3D samples through public Toolkit/Automation owners."""
import base64
import json
from pathlib import Path
import struct
import time

from ailu.transport import McpError

CUBE = "engine://Meshs/src_res/cube.alasset"
SPHERE = "engine://Meshs/src_res/sphere.alasset"


def Palette(game):
    # Original tiny glTF sources are imported through the ordinary AssetEditor owner.
    # Only their resulting Material GUIDs are reused on the engine primitive meshes.
    if not game._allow_write or game._write_blocked:
        raise PermissionError("Palette source creation requires an authorized writable connection")
    state = game.Call("editor.get_state")
    if state.get("editor_mode") != "edit" or Path(state["project_path"]).resolve() != game._project.resolve():
        raise ValueError("Palette creation requires the connected project in Edit mode")
    result = {}
    (game._project / "Assets/Imported/KitPalette").mkdir(parents=True, exist_ok=True)
    data = struct.pack("<9f3H", 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 2, 1)
    for name, color in (("Ground", [.12, .22, .16, 1]), ("Cells", [.26, .4, .3, 1]),
                        ("Facility", [.72, .32, .07, 1]), ("Ghost", [.12, .65, .8, 1])):
        document = dict(asset=dict(version="2.0", generator="AiluEngine M4 original palette"),
            buffers=[dict(byteLength=len(data), uri="data:application/octet-stream;base64," + base64.b64encode(data).decode("ascii"))],
            bufferViews=[dict(buffer=0, byteOffset=0, byteLength=36, target=34962), dict(buffer=0, byteOffset=36, byteLength=6, target=34963)],
            accessors=[dict(bufferView=0, componentType=5126, count=3, type="VEC3", min=[0, 0, 0], max=[1, 0, 1]),
                       dict(bufferView=1, componentType=5123, count=3, type="SCALAR")],
            materials=[dict(name=name, pbrMetallicRoughness=dict(baseColorFactor=color, metallicFactor=0, roughnessFactor=1))],
            meshes=[dict(name="Palette", primitives=[dict(attributes=dict(POSITION=0), indices=1, material=0)])],
            nodes=[dict(mesh=0)], scenes=[dict(nodes=[0])], scene=0)
        source = game._project / "Assets/Art/KitPalette" / (name + ".gltf")
        source.parent.mkdir(parents=True, exist_ok=True)
        if source.exists():
            raise ValueError("Palette source already exists; author a fresh sample project")
        with source.open("x", encoding="utf-8") as stream:
            json.dump(document, stream)
        imported = game.ImportMesh("project://Art/KitPalette/" + name + ".gltf", "project://Imported/KitPalette/" + name)
        materials = [item for item in imported["outputs"] if item["type"] == "Ailu.Render.Material"]
        if len(materials) != 1:
            raise RuntimeError("Expected one owner-created palette material")
        result[name] = materials[0]["path"]
    return result


def Build(game, repo, kind):
    if kind not in ("park", "training"):
        raise ValueError("Expected park or training")
    install = game.Kit().Install(["movement", "camera", "interaction", "economy", "placement"])
    actions = [dict(name=name, type="button", bindings=["<Keyboard>/" + key]) for name, key in (
        ("Place", "p"), ("Remove", "r"), ("Cancel", "c"), ("Interact", "e"), ("Invalid", "i"), ("Fail", "f"),
        ("Expensive", "b"), ("NextCell", "n"), ("OrbitLeft", "q"), ("Zoom", "z"))]
    actions.append(dict(name="KitInputReady", type="button", bindings=[]))
    for name, positive, negative in (("MoveX", "d", "a"), ("MoveY", "w", "s")):
        actions.append(dict(name=name, type="axis1d", positive="<Keyboard>/" + positive, negative="<Keyboard>/" + negative))
    input_asset = game.Call("asset.create", dict(kind="input_action", asset_path="project://Input/KitInput.alasset",
        action_maps=[dict(name="KitActions", actions=actions)], contexts=[dict(name="KitPark" if kind == "park" else "KitTraining", action_maps=["KitActions"])]))
    palette = Palette(game)
    from NativeUIAuthoringAcceptance import Node, NormalizeChildReferences
    schema = {item["type"].split("::")[-1]: item for item in game.Call("ui.describe")["controls"]}
    root = Node(schema, "Canvas", "KitHudRoot")
    root["_children"] = []
    labels = (("TitleText", "GARDEN WORKSHOP" if kind == "park" else "TRAINING GARDEN"),
        ("BalanceText", "Balance: 100"), ("ResultText", "Ready"),
        ("ControlsText", "P build 25 | R remove (no refund) | E interact | C cancel | N next cell" if kind == "park" else
            "WASD move | E purchase training token (10) | Q orbit | Z zoom"))
    for index, (name, text) in enumerate(labels):
        node = Node(schema, "Text", name, "Canvas", (1150, 42), (35, 28 + index * 47))
        node["_text"] = text
        node["_style_override"]["_override_mask"] = (1 << 8) | (1 << 2)
        node["_style_override"]["_content_color"] = [1, 1, 1, 1]
        node["_style_override"]["_font_size"] = 28 if index == 0 else 24
        root["_children"].append(node)
    NormalizeChildReferences(root)
    hud = game.Call("asset.create", dict(kind="widget", asset_path="project://UI/KitHud.alasset",
        widget=dict(_design_size=[1280, 720], _root=root)))
    plan = game.Scene().Plan()
    seed = plan.Spawn("FacilitySeed", mesh=CUBE, materials=[palette["Facility"]], position=(40, 0.65, 40), scale=(1.4, 1.3, 1.4), local_id="seed")
    top = plan.Spawn("FacilityRoof", mesh=SPHERE, materials=[palette["Facility"]], position=(0, 0.7, 0), scale=(1.3, 0.35, 1.3), parent=seed)
    seed = plan.Apply()["entity_guids"]["seed"]
    prefab = game.Call("asset.create", dict(kind="prefab", asset_path="project://Prefabs/Facility.alasset", entity_guid=seed))
    # The only undoable command since the seed transaction is none: asset creation is non-Undo.
    # Retire the temporary source hierarchy using that exact ordinary transaction's Undo.
    game.Call("editor.undo")
    deadline = time.monotonic() + 20
    while True:
        try:
            game.Call("scene.inspect_entity", dict(entity_guid=seed))
        except McpError as error:
            if error.code != "entity_not_found":
                raise
            break
        if time.monotonic() >= deadline:
            raise TimeoutError("Prefab source hierarchy did not reach its normal deletion safe point")
        time.sleep(0.05)
    script_source = (Path(repo) / "Tools/GameCreation/examples/gameplay_kit" / (kind + ".lua")).read_text(encoding="utf-8-sig")
    controller = game.ScriptCreate("project://Scripts/Controller.alasset", script_source)
    plan = game.Scene().Plan()
    plan.Spawn("Ground", mesh=CUBE, materials=[palette["Ground"]], position=(2, -0.3, 2), scale=(20, 0.5, 20), local_id="ground")
    for x in range(4):
        for z in range(3):
            plan.Spawn("Cell_%d_%d" % (x,z), mesh=CUBE, materials=[palette["Cells"]], position=(x * 2, 0, z * 2), scale=(1.8, 0.08, 1.8))
    player = plan.Spawn("Player", mesh=SPHERE, materials=[palette["Ghost"]], position=(-2, 0.6, 0), scale=(0.7, 1.2, 0.7), local_id="player")
    plan.Spawn("TrainingPost", mesh=CUBE, materials=[palette["Facility"]], position=(-1, 0.7, 0), scale=(0.5, 1.4, 0.5), local_id="post")
    ghost = plan.Spawn("PlacementGhost", mesh=CUBE, materials=[palette["Ghost"]], position=(0, 0.08, 0), scale=(1.6, 0.08, 1.6), local_id="ghost")
    camera = plan.CreateEntity("KitCamera", local_id="camera")
    plan.AddComponent(camera, "Ailu.ECS.CCamera")
    plan.SetProperty(camera, "Ailu.ECS.TagComponent", "_tag", "MainCamera")
    plan.SetProperty(camera, "Ailu.ECS.TransformComponent", "_local_transform._position", [4, 12, -15])
    light = plan.CreateEntity("KitSun")
    plan.AddComponent(light, "Ailu.ECS.LightComponent")
    plan.SetProperty(light, "Ailu.ECS.LightComponent", "_type", "kDirectional")
    plan.SetProperty(light, "Ailu.ECS.LightComponent", "_light._intensity_unit", "kLux")
    plan.SetProperty(light, "Ailu.ECS.LightComponent", "_light._intensity", 3000.0)
    plan.SetProperty(light, "Ailu.ECS.TransformComponent", "_local_transform._rotation", [0.35, 0.2, -0.075, 0.9120718173])
    owner = plan.CreateEntity("KitController", local_id="controller")
    plan.AddComponent(owner, "Ailu.ECS.ScriptComponent")
    plan.SetProperty(owner, "Ailu.ECS.ScriptComponent", "_script_asset", controller["asset_guid"])
    preview = plan.Preview()
    receipt = plan.Apply()
    state = game.Call("editor.get_state")
    game.Call("scene.set_hud", dict(scene_guid=state["scene_guid"], expected_scene_revision=state["scene_edit_revision"],
        widget_asset_guid=hud["asset_guid"]))
    game.Scene().Save()
    return dict(kind=kind, entities=receipt["entity_guids"], assets=dict(controller=controller["asset_guid"],
        hud=hud["asset_guid"], input=input_asset["asset_guid"], prefab=prefab["asset_guid"]), install=install, preview=preview)
