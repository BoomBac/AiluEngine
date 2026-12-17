"""M5 park dashboard/pause composition over the ordinary M4 sample owners."""
import math
from pathlib import Path
import shutil

from gameplay_kit.author import Build as BuildPark

kCamera = "Ailu.ECS.CCamera"
kTransform = "Ailu.ECS.TransformComponent"
kLight = "Ailu.ECS.LightComponent"


def Layouts(ui):
    """Construct the same authored layouts for creation and idempotency checks."""
    controls = [
        ui.text("GARDEN WORKSHOP", id="TitleText", role="emphasis", font_size=24, size=(340, 38)),
        ui.text("Balance: 100", id="BalanceText", role="monospace", font_size=20, size=(340, 34)),
        ui.text("Visitors: 0 / 0", id="VisitorsText", font_size=20, size=(340, 32)),
        ui.progress(id="CapacityBar", value=0, size=(340, 20)),
        ui.text("Ready", id="ResultText", font_size=20, size=(340, 30)),
        ui.button("Build facility - 25", id="BuildButton", font_size=20, size=(340, 44)),
        ui.button("Pause park", id="PauseButton", font_size=20, size=(340, 44)),
    ]
    hud = ui.canvas(id="HudCanvas", children=[
        ui.dashboard(id="Dashboard", children=controls, position=(24, 24), size=(388, 420))])
    menu = ui.canvas(id="MenuCanvas", children=[ui.pause_menu(id="PauseMenu", title="PARK PAUSED",
        actions=[("ResumeButton", "Resume park")], position=(420, 220), size=(440, 220))])
    return dict(hud=hud, menu=menu)


def Build(game, repo):
    result = BuildPark(game, repo, "park")
    ui = game.UI()
    layouts = Layouts(ui)
    hud = ui.create("project://UI/ParkDashboard.alasset", layouts["hud"], design_size=(1280, 720))
    menu = ui.create("project://UI/ParkPause.alasset", layouts["menu"], design_size=(1280, 720))
    source = (Path(repo) / "Tools/GameCreation/examples/ui_kit/park.lua").read_text(encoding="utf-8-sig")
    current = game.ScriptStatus("project://Scripts/Controller.alasset")
    controller = game.ScriptUpdate("project://Scripts/Controller.alasset", source, current["source_hash"],
        expected_asset_guid=current["asset_guid"])
    current_scene = game.Call("editor.get_state")
    game.Call("scene.set_hud", dict(scene_guid=current_scene["scene_guid"],
        expected_scene_revision=current_scene["scene_edit_revision"], widget_asset_guid=hud["asset_guid"]))
    scene = game.Scene()
    plan = scene.Plan()
    camera = result["entities"]["camera"]
    plan.SetProperty(camera, kTransform, "_local_transform._position", [3, 10.3, -11.5])
    plan.SetProperty(camera, kTransform, "_local_transform._rotation", [math.sin(.325), 0, 0, math.cos(.325)])
    plan.SetProperty(camera, kCamera, "physical_settings.exposure_mode", "kLegacyManual")
    suns = scene.Query(name="KitSun", name_match="exact")["items"]
    if len(suns) != 1:
        raise ValueError("The fresh M4 fixture must have one owned sun")
    sun = suns[0]["entity_guid"]
    plan.SetProperty(sun, kLight, "_light._intensity", 0.0)
    plan.Preview()
    plan.Apply()
    state = game.Visuals().Capture(scene, sun)
    visual = game.Visuals().Preview("stylized-outdoor", scene, state=state)
    state = game.Visuals().Apply(visual)
    result["visual_state"] = state
    result["entities"]["sun"] = sun
    result["assets"].update(hud=hud["asset_guid"], menu=menu["asset_guid"], controller=current["asset_guid"])
    game.Scene().Save()
    result["builder"] = dict(hud=ui.inspect("project://UI/ParkDashboard.alasset"), menu=ui.inspect("project://UI/ParkPause.alasset"))
    result["source_update"] = controller
    return result


def Build2D(game, repo):
    """A source-imported ordinary Sprite and explicit camera, without HUD or lighting dependency."""
    if not game._allow_write or game._write_blocked:
        raise PermissionError("Writable authoring connection required")
    state = game.Call("editor.get_state")
    if state["editor_mode"] != "edit" or Path(state["project_path"]).resolve() != game._project.resolve():
        raise ValueError("Use the connected task-owned Edit project")
    source = game._project / "Assets/Art/DefaultAlbedo.jpg"
    source.parent.mkdir(parents=True, exist_ok=True)
    with (Path(repo) / "Engine/Res/Textures/Default_albedo.jpg").open("rb") as original, source.open("xb") as target:
        shutil.copyfileobj(original, target)
    texture = game.Call("asset.create", dict(kind="texture", asset_path="project://Textures/DefaultAlbedo.alasset",
        source_path="project://Art/DefaultAlbedo.jpg"))
    sprite = game.Call("asset.create", dict(kind="sprite", asset_path="project://Sprites/Unlit.alasset",
        texture_guid=texture["asset_guid"], size=3.0))
    scene = game.Scene()
    plan = scene.Plan()
    entity = plan.CreateEntity("UnlitSprite", local_id="sprite")
    plan.AddComponent(entity, "Ailu.ECS.SpriteRendererComponent")
    plan.SetProperty(entity, "Ailu.ECS.SpriteRendererComponent", "_sprite_guid", sprite["asset_guid"])
    plan.SetProperty(entity, "Ailu.ECS.SpriteRendererComponent", "_color",
        dict(type="color", space="srgb", value=[.2, .7, 1, 1]))
    camera = plan.CreateEntity("UnlitCamera", local_id="camera")
    plan.AddComponent(camera, kCamera)
    plan.SetProperty(camera, "Ailu.ECS.TagComponent", "_tag", "MainCamera")
    plan.SetProperty(camera, kTransform, "_local_transform._position", [0, 0, -8])
    plan.SetProperty(camera, kCamera, "physical_settings.exposure_mode", "kLegacyManual")
    plan.SetProperty(camera, kCamera, "_camera._size", 8.0)
    plan.SetProperty(camera, kCamera, "_camera._near_clip", .01)
    plan.SetProperty(camera, kCamera, "_camera._far_clip", 100.0)
    plan.Preview()
    receipt = plan.Apply()
    state = game.Visuals().Create(scene)
    state = game.Visuals().Apply(game.Visuals().Preview("2d-unlit", scene, state=state,
        camera_guid=receipt["entity_guids"]["camera"]))
    scene.Save()
    return dict(entities=receipt["entity_guids"], visual_state=state,
        assets=dict(sprite=sprite["asset_guid"], texture=texture["asset_guid"]))
