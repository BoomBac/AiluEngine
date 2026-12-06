"""M0 strict Player baseline using the existing native probe and completed lifecycle logs."""
import argparse
import importlib.util
import json
from pathlib import Path
import sys
sys.dont_write_bytecode = True


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--package", required=True, type=Path)
    parser.add_argument("--verify-tool", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--desktop-module", action="append", default=[], type=Path)
    parser.add_argument("--repetitions", type=int, default=3)
    args = parser.parse_args()
    if args.repetitions < 1:
        parser.error("--repetitions must be positive")
    root = args.output.resolve()
    if root.exists() or not root.is_relative_to(Path("F:/AiluEngine/TestArtifacts").resolve()):
        raise ValueError("Use a fresh task-specific F-drive directory")
    root.mkdir(parents=True)
    spec = importlib.util.spec_from_file_location("player_delivery", Path(__file__).with_name("PlayerDeliverySmoke.py"))
    delivery = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(delivery)
    outcomes = []
    for iteration in range(1, args.repetitions + 1):
        run = delivery.PlayerDeliveryRun(args.package, root / f"run-{iteration}", args.verify_tool,
                                        "project://Scenes/Main.almap", desktop_modules=args.desktop_module)
        passed = False
        try:
            run.PrepareRun()
            run.Start()
            run.WaitForPhase("loading", 30)
            run.WaitForPhase("init", 120)
            run.WaitForPhase("first-frame", 60)
            run.Close(30)
            # FileAppender may buffer the last startup lines while alive; verify them after the native normal-exit proof.
            lines = (run.probe_directory / "FileAppender_log.txt").read_text(encoding="utf-8-sig", errors="replace").splitlines()
            counts = {name: sum(f"[AssetStreamingM0] Observe:{name}" in line for line in lines) for name in ("on_create", "on_destroy")}
            run.record["script_lifecycle_counts"] = counts
            run.record["script_log_observation_phase"] = "after native normal-exit proof and FileAppender flush"
            if any(count != 1 for count in counts.values()):
                raise RuntimeError(f"Expected one script creation/destruction, observed {counts}")
            errors = [line for line in lines if "[ERROR]" in line or "[FATAL]" in line]
            run.record["native_log_errors"] = errors
            if errors:
                raise RuntimeError(f"Native log has {len(errors)} ERROR/FATAL records")
            passed = True
        except Exception as error:
            run.record["error"] = repr(error)
        finally:
            try:
                run.Cleanup()
            except Exception as error:
                passed = False
                run.record["cleanup_error"] = repr(error)
            run.record["passed"] = passed
            if run._owns_output:
                delivery.SaveJson(run.output / "result.json", run.record)
        outcomes.append({"iteration": iteration, "passed": passed, "output": str(run.output),
                         "runtime": run.record.get("runtime"), "error": run.record.get("error")})
        delivery.SaveJson(root / "results.json", outcomes)
        print(json.dumps(outcomes[-1], ensure_ascii=False), flush=True)
        if not passed:
            return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(Main())
