"""Small JSON CLI for an explicitly selected project and MCP runner."""
import argparse
import json
from pathlib import Path
import sys

from .playtest import LoadPlaytestSpec, PlaytestValidationError, SpecHash
from .sdk import connect
from .transport import McpError


def Main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--project")
    parser.add_argument("--runner", help='JSON argv, e.g. ["dotnet", "F:/tools/AiluMcpServer.dll"]')
    parser.add_argument("--allow-write", action="store_true", help="Local opt-in; Editor host must separately grant permission")
    parser.add_argument("--timeout", type=float, default=60)
    parser.add_argument("--trace", type=Path, help="JSONL request/response evidence path")
    commands = parser.add_subparsers(dest="command", required=True)
    inspect = commands.add_parser("inspect")
    inspect.add_argument("--entity", help="Inspect an exact persistent entity GUID")
    inspect.add_argument("--domain", help="List discoverable tool schemas for this domain")
    apply = commands.add_parser("apply")
    apply.add_argument("recipe", type=Path)
    apply.add_argument("--preview", action="store_true")
    apply.add_argument("--scene-guid", help="Scene GUID observed during review")
    apply.add_argument("--expected-scene-revision", type=int, help="Revision observed during review")
    capture = commands.add_parser("capture")
    capture.add_argument("--view", default="scene", choices=("scene", "game"))
    capture.add_argument("--output", type=Path, required=True)
    script_status = commands.add_parser("script-status")
    script_status.add_argument("uri")
    script_validate = commands.add_parser("script-validate")
    script_validate.add_argument("uri")
    script_validate.add_argument("--source", type=Path, help="Optional source to compile without execution")
    script_update = commands.add_parser("script-update")
    script_update.add_argument("uri")
    script_update.add_argument("--source", type=Path, required=True)
    script_update.add_argument("--expected-hash", required=True, help="Exact source hash observed before editing")
    script_update.add_argument("--expected-guid", required=True, help="Script GUID from the same reviewed status/receipt")
    for name in ("assets-rebuild", "assets-refresh", "assets-status"):
        commands.add_parser(name)
    assets_search = commands.add_parser("assets-search")
    assets_search.add_argument("query", nargs="?", default="")
    assets_search.add_argument("--type")
    assets_search.add_argument("--tag", action="append", default=[])
    assets_search.add_argument("--style")
    assets_search.add_argument("--size-min", type=float, help="Largest local AABB dimension in meters")
    assets_search.add_argument("--size-max", type=float, help="Largest local AABB dimension in meters")
    assets_search.add_argument("--limit", type=int, default=20)
    asset_previews = commands.add_parser("assets-preview")
    asset_previews.add_argument("uris", nargs="+", help="1..8 exact asset URIs or GUIDs")
    asset_previews.add_argument("--project-guid", required=True)
    asset_previews.add_argument("--output", type=Path, required=True, help="New project/.ailu/game-creation/previews/<run> directory")
    asset_previews.add_argument("--resolution", type=int, default=256, choices=(128, 256))
    pt_validate = commands.add_parser("playtest-validate")
    pt_validate.add_argument("spec", type=Path, help="Playtest JSON spec file")
    pt_run = commands.add_parser("playtest")
    pt_run.add_argument("spec", type=Path, help="Playtest JSON spec file")
    pt_run.add_argument("--output", type=Path, required=True, help="Fresh playtest artifacts directory")
    args = parser.parse_args(argv)
    try:
        if args.command == "playtest-validate":
            spec = LoadPlaytestSpec(args.spec)
            print(json.dumps({"ok": True, "result": {"valid": True, "spec_hash": SpecHash(spec), "spec": spec}},
                             ensure_ascii=False, allow_nan=False))
            return 0
        if not args.project or not args.runner:
            raise ValueError("--project and --runner are required")
        runner = json.loads(args.runner)
        if not isinstance(runner, list) or not runner or not all(isinstance(item, str) and item for item in runner):
            raise ValueError("--runner must be a nonempty JSON argv array")
        with connect(project=args.project, runner=runner, allow_write=args.allow_write, timeout=args.timeout, trace_path=args.trace) as game:
            if args.command == "inspect":
                if args.domain:
                    result = game.Capabilities(domain=args.domain)
                elif args.entity:
                    result = game.Scene().Inspect(args.entity)
                else:
                    result = game.Call("editor.get_state")
            elif args.command == "apply":
                if args.recipe.stat().st_size > 4 * 1024 * 1024:
                    raise ValueError("Recipe file exceeds 4 MiB")
                recipe = json.loads(args.recipe.read_text(encoding="utf-8-sig"))
                if not args.preview and (args.scene_guid is None or args.expected_scene_revision is None):
                    raise ValueError("Apply requires --scene-guid and --expected-scene-revision from the reviewed scene")
                result = game.RecipePreview(recipe) if args.preview else game.RecipeApply(
                    recipe, scene_guid=args.scene_guid, expected_scene_revision=args.expected_scene_revision)
            elif args.command == "assets-preview":
                result = game.AssetPreviews().ContactSheet(args.uris, project_guid=args.project_guid, output=args.output,
                                                          resolution=args.resolution)
            elif args.command.startswith("assets-"):
                catalog = game.Assets()
                if args.command == "assets-rebuild":
                    result = catalog.Rebuild()
                elif args.command == "assets-refresh":
                    result = catalog.Refresh()
                elif args.command == "assets-status":
                    result = catalog.Status()
                else:
                    result = catalog.Search(args.query, type=args.type, tags=args.tag, style=args.style,
                                            size_min=args.size_min, size_max=args.size_max, limit=args.limit)
            elif args.command in ("script-status", "script-validate", "script-update"):
                source = None
                if args.command != "script-status" and args.source is not None:
                    if args.source.stat().st_size > 4 * 1024 * 1024:
                        raise ValueError("Script source exceeds 4 MiB")
                    source = args.source.read_bytes().decode("utf-8")
                if args.command == "script-status":
                    result = game.ScriptStatus(args.uri)
                elif args.command == "script-validate":
                    result = game.ScriptValidate(args.uri, source)
                else:
                    result = game.ScriptUpdate(args.uri, source, args.expected_hash, expected_asset_guid=args.expected_guid)
            elif args.command == "playtest":
                result = game.Playtest().Run(args.spec, args.output)
            else:
                result = game.Capture(view=args.view, output=args.output)
        ok = not (args.command == "script-validate" and isinstance(result, dict) and result.get("valid") is False)
        if args.command == "playtest" and isinstance(result, dict) and result.get("passed") is False:
            ok = False
        print(json.dumps({"ok": ok, "result": result}, ensure_ascii=False, allow_nan=False))
        return 0 if ok else 1
    except McpError as error:
        print(json.dumps({"ok": False, "error": {"code": error.code, "message": str(error), "details": error.details,
                                                "request_id": error.request_id}}, ensure_ascii=False), file=sys.stdout)
        return 1
    except PermissionError as error:
        print(json.dumps({"ok": False, "error": {"code": "permission_denied", "message": str(error)}}, ensure_ascii=False))
        return 1
    except (OSError, ValueError, TypeError, KeyError, RuntimeError, PlaytestValidationError) as error:
        print(json.dumps({"ok": False, "error": {"code": "invalid_input", "message": str(error)}}, ensure_ascii=False))
        return 2


if __name__ == "__main__":
    sys.exit(Main())
