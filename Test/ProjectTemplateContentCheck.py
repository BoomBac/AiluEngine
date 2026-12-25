"""Validate shipped project template inputs without running authoring or using a developer cache."""

import argparse
import json
from pathlib import Path
import re
import subprocess


def Load(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--repository", type=Path, default=Path(__file__).resolve().parents[1])
    args = parser.parse_args()
    repository = args.repository.resolve()
    root = repository / "Engine/Res/ProjTemplate"
    manifest = Load(root / "templates.json")
    expected = {"empty", "space-shooter", "top-down-shooter", "platformer", "first-person", "third-person", "rendering-showcase", "rpg", "ui-showcase"}
    assert {entry["id"] for entry in manifest["templates"]} == expected
    engine_assets = {entry["guid"] for entry in Load(repository / "Engine/Res/assetdb.alasset")["assets"]}
    uuid = re.compile(r"^[0-9a-f]{8}-(?:[0-9a-f]{4}-){3}[0-9a-f]{12}$", re.IGNORECASE)
    reports = []
    for entry in manifest["templates"]:
        directory = root / entry["content_directory"]
        descriptor = Load(directory / entry["project_descriptor"])
        assert descriptor["_startup_scene"] == entry["startup_scene"]
        assets_root = directory / descriptor["_asset_directory"]
        scene = Load(assets_root / entry["startup_scene"].removeprefix("project://"))
        if entry["id"] == "empty":
            continue
        assert len(scene["_entities"]) > 0, entry["id"]
        assert not any(path.name in {"Library", "Build", "Saved", "Intermediate", "Fixture", ".ailu"} for path in directory.rglob("*"))
        seed = Load(directory / "Config/TemplateAssetDatabase.json")["assets"]
        by_uri = {asset["path"]: asset for asset in seed}
        assert len(seed) == len(by_uri)
        project_guids = {asset["guid"] for asset in seed}
        assert len(project_guids) == len(seed)
        documents = list(assets_root.rglob("*.alasset")) + list(assets_root.rglob("*.almap"))
        assert len(documents) == len(seed)
        for path in documents:
            document = Load(path)
            header = document["_header"]
            uri = "project://" + path.relative_to(assets_root).as_posix()
            assert by_uri[uri] == dict(guid=header["_guid"], path=uri, type=header["_asset_type"]), uri
            source = document.get("_file") or document.get("_source_file")
            if source:
                assert not Path(source).is_absolute() and ":" not in source and ".." not in Path(source).parts, (uri, source)
                assert (path.parent / source).is_file(), (uri, source)
            text = path.read_text(encoding="utf-8-sig")
            assert not re.search(r"[A-Za-z]:[/\\\\]", text), path

            def CheckReferences(value, key=""):
                if isinstance(value, dict):
                    for field, child in value.items():
                        CheckReferences(child, field)
                elif isinstance(value, list):
                    for child in value:
                        CheckReferences(child, key)
                elif isinstance(value, str) and uuid.match(value) and key in {
                    "_script_guid", "_sprite_guid", "_material_guid", "_mesh_guid", "_texture_guid", "_game_ui_asset_guid"
                }:
                    assert value in project_guids or value in engine_assets, (path, key, value)

            CheckReferences(document)
        profile = Load(directory / "Config/BuildProfiles.json")["profiles"]["windows_development"]
        assert profile["shaderPolicy"] == "strict" and profile["dynamicReferencePolicy"] == "strict"
        assert set(by_uri) <= set(profile["scenes"] + profile["additionalAssets"])
        for uri in profile["additionalAssets"]:
            if uri.startswith("engine://"):
                assert (repository / "Engine/Res" / uri.removeprefix("engine://")).is_file(), uri
        for lua in assets_root.rglob("*.lua"):
            for uri in re.findall(r'"(project://[^"\n]+)"', lua.read_text(encoding="utf-8-sig")):
                assert uri in by_uri, (lua, "unregistered script resource", uri)
        assert any((directory / "Notices").iterdir())
        required = [str(path.relative_to(repository)) for path in directory.rglob("*") if path.is_file()]
        ignored = subprocess.run(["git", "check-ignore", "--no-index", "--stdin"], cwd=repository, input="\n".join(required),
                                 text=True, capture_output=True, check=False)
        assert ignored.returncode in {0, 1}, ignored.stderr
        assert not ignored.stdout.strip(), ignored.stdout
        reports.append(dict(id=entry["id"], assets=len(seed), entities=len(scene["_entities"])))
    print(json.dumps(dict(status="PASS", templates=reports), indent=2))


if __name__ == "__main__":
    Main()
