"""Exercise the SDK Prefab helper through a task-owned Editor and published assets."""
import argparse
import hashlib
import json
from pathlib import Path
import sys
import time
import traceback
import uuid

sys.dont_write_bytecode = True
from acceptance import Fixture, RunEditor, Write


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("repo", "editor", "mcp", "output"):
        parser.add_argument("--" + name, required=True, type=Path)
    args = parser.parse_args()
    repo, output = args.repo.resolve(), args.output.resolve()
    sys.path.insert(0, str(repo / "Tools/GameCreation"))
    from ailu import connect
    from ailu.transport import McpError

    project, descriptor, runtime = Fixture(repo, output)
    runner = ["dotnet", str(args.mcp.resolve())]
    report = dict(result="FAIL", editor_sha256=hashlib.sha256(args.editor.read_bytes()).hexdigest(),
                  mcp_sha256=hashlib.sha256(args.mcp.read_bytes()).hexdigest(), project=str(project), command=sys.argv)
    identity = {}

    def Inspect(game, guid):
        return game.Call("scene.inspect_entity", dict(entity_guid=guid, include_properties=True))

    def Check(game):
        seed_root, seed_child = Inspect(game, identity["seed_root"]), Inspect(game, identity["seed_child"])
        root, child = Inspect(game, identity["root"]), Inspect(game, identity["child"])
        assert seed_child["parent_guid"] == identity["seed_root"], seed_child
        assert root["entity_guid"] == identity["root"], root
        assert child["parent_guid"] == identity["root"], child
        assert seed_root["entity_guid"] == identity["seed_root"], seed_root
        assert len(set(identity[key] for key in ("seed_root", "seed_child", "root", "child"))) == 4
        return dict(seed_root=seed_root, seed_child=seed_child, root=root, child=child)

    def WaitDeleted(game, guids):
        deadline = time.monotonic() + 20
        while time.monotonic() < deadline:
            remaining = []
            for guid in guids:
                try:
                    Inspect(game, guid)
                    remaining.append(guid)
                except McpError as error:
                    if error.code != "entity_not_found":
                        raise
            if not remaining:
                return
            time.sleep(0.2)
        raise TimeoutError(f"Prefab deletion safe point not reached: {remaining}")

    def Create():
        with connect(project=project, runner=runner, allow_write=True, trace_path=output / "create.trace.jsonl") as game:
            plan = game.Scene().Plan()
            root = plan.CreateEntity("PrefabSeed", local_id="seed")
            child = plan.CreateEntity("PrefabSeedChild", local_id="child")
            plan.SetParent(child, root)
            plan.SetProperty(child, "Ailu.ECS.TransformComponent", "_local_transform._position", [1, 2, 3])
            report["seed_preview"] = plan.Preview()
            receipt = plan.Apply()
            identity["seed_root"] = receipt["entity_guids"]["seed"]
            identity["seed_child"] = receipt["entity_guids"]["child"]
            seed_before = Inspect(game, identity["seed_root"]), Inspect(game, identity["seed_child"])
            assert seed_before[1]["parent_guid"] == identity["seed_root"]
            created = game.Call("asset.create", dict(kind="prefab", asset_path="project://Prefabs/Seed.alasset",
                                                     entity_guid=identity["seed_root"]))
            inspected = game.Call("asset.inspect", dict(asset_guid=created["asset_guid"]))
            assert inspected["type"] == "Ailu.PrefabAssetDocument", inspected
            revision = inspected["published_revision"]
            assert type(revision) is int and revision > 0, inspected
            identity["prefab"] = created["asset_guid"]
            identity["root"], identity["child"] = str(uuid.uuid4()), str(uuid.uuid4())
            report["prefab"] = inspected

            stale = game.Scene().Plan()
            stale.InstantiatePrefab("project://Prefabs/Seed.alasset", [str(uuid.uuid4()), str(uuid.uuid4())], revision + 1)
            try:
                stale.Apply()
            except McpError as error:
                assert error.code == "recipe_conflict", error
                report["stale_revision"] = dict(code=error.code, details=error.details)
            else:
                raise AssertionError("Stale Prefab revision was accepted")

            instance = game.Scene().Plan()
            actual_root = instance.InstantiatePrefab("project://Prefabs/Seed.alasset", [identity["root"], identity["child"]], revision)
            assert actual_root == identity["root"]
            report["preview"] = instance.Preview()
            report["apply"] = instance.Apply()
            report["before_undo"] = Check(game)
            game.Call("editor.undo")
            WaitDeleted(game, (identity["root"], identity["child"]))
            assert (Inspect(game, identity["seed_root"]), Inspect(game, identity["seed_child"])) == seed_before
            game.Call("editor.redo")
            report["after_redo"] = Check(game)
            game.Scene().Save()
            report["saved"] = game.Call("editor.get_state")
            Write(output / "identities.json", identity)

    def Reopen():
        with connect(project=project, runner=runner, trace_path=output / "reopen.trace.jsonl") as game:
            report["reopened"] = Check(game)
            asset = game.Call("asset.inspect", dict(asset_guid=identity["prefab"]))
            assert asset["type"] == "Ailu.PrefabAssetDocument" and asset["published_revision"] > 0, asset
            report["reopened_prefab"] = asset

    try:
        RunEditor(args.editor, descriptor, runtime, True, "create", output, Create)
        RunEditor(args.editor, descriptor, runtime, False, "reopen", output, Reopen)
        report["result"] = "PASS"
    except Exception:
        report["error"] = traceback.format_exc()
        raise
    finally:
        Write(output / "report.json", report)


if __name__ == "__main__":
    Main()
