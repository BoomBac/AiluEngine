"""M6 native playtest acceptance: Park + Training playtests, red-green repair, reopen replay and cleanup."""
import argparse
import ctypes
from ctypes import wintypes
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import traceback

sys.dont_write_bytecode = True
from acceptance import Fixture, RunEditor, Write


def Digest(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def AuditHidden(project, label, records):
    session = json.loads((project / ".ailu/editor_session.json").read_text(encoding="utf-8-sig"))
    user32 = ctypes.WinDLL("user32", use_last_error=True)
    user32.GetForegroundWindow.restype = wintypes.HWND
    user32.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
    user32.IsWindowVisible.argtypes = [wintypes.HWND]
    callback = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    windows = []

    def Owner(hwnd):
        pid = wintypes.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(pid))
        return pid.value

    @callback
    def Visit(hwnd, _):
        if Owner(hwnd) == session["pid"]:
            windows.append(dict(handle=int(hwnd), visible=bool(user32.IsWindowVisible(hwnd))))
        return True

    user32.EnumWindows(Visit, 0)
    sample = dict(label=label, pid=session["pid"], foreground_pid=Owner(user32.GetForegroundWindow()), windows=windows)
    records.append(sample)
    assert sample["foreground_pid"] != session["pid"] and windows and not any(w["visible"] for w in windows), sample


def RunCli(repo, project, runner, args_list, output_prefix):
    env = os.environ.copy()
    env["PYTHONPATH"] = str(repo / "Tools/GameCreation")
    cmd = [sys.executable, "-B", "-m", "ailu", "--project", str(project), "--runner", json.dumps(runner),
           "--allow-write", "--trace", str(output_prefix) + ".trace.jsonl", *args_list]
    res = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", timeout=180, env=env)
    Path(str(output_prefix) + ".stdout.json").write_text(res.stdout, encoding="utf-8")
    Path(str(output_prefix) + ".stderr.log").write_text(res.stderr, encoding="utf-8")
    parsed = json.loads(res.stdout)
    return res.returncode, parsed


def CaptureGitProvenance(repo, output):
    try:
        diff = subprocess.check_output(["git", "-C", str(repo), "diff", "--binary"], stderr=subprocess.PIPE)
        head = subprocess.check_output(["git", "-C", str(repo), "rev-parse", "HEAD"], text=True, stderr=subprocess.PIPE).strip()
        (output / "source.diff").write_bytes(diff)
        return dict(mode="worktree", commit=head, source_diff_sha256=hashlib.sha256(diff).hexdigest())
    except subprocess.CalledProcessError as err:
        dot_git = repo / ".git"
        if dot_git.is_file() and "gitdir:" in dot_git.read_text(encoding="utf-8"):
            # Fallback if OneDrive stripped worktree admin metadata while main .git remains intact.
            main_git = Path("C:/Users/liusongchen_e/OneDrive/AiluEngine/.git")
            if main_git.is_dir():
                with tempfile.TemporaryDirectory() as tmp:
                    env = os.environ.copy()
                    env["GIT_INDEX_FILE"] = str(Path(tmp) / "index")
                    head = subprocess.check_output(["git", "--git-dir", str(main_git), "rev-parse", "codex/game-creation-m1"],
                                                   text=True, env=env).strip()
                    subprocess.check_call(["git", "--git-dir", str(main_git), "read-tree", head], env=env)
                    diff = subprocess.check_output(["git", "--git-dir", str(main_git), "--work-tree", str(repo),
                                                    "diff", "--ignore-submodules", "--binary"], env=env)
                    (output / "source.diff").write_bytes(diff)
                    return dict(mode="main_git_fallback", commit=head, warning=err.stderr.decode("utf-8", "replace").strip(),
                                source_diff_sha256=hashlib.sha256(diff).hexdigest())
        return dict(mode="unavailable", error=err.stderr.decode("utf-8", "replace").strip())


def CheckImages(captures):
    from PIL import Image, ImageStat
    results = []
    for cap in captures:
        path = Path(cap["path"])
        with Image.open(path) as img:
            rgb = img.convert("RGB")
            stat = ImageStat.Stat(rgb)
            assert max(stat.stddev) > 1.0, ("Empty/flat capture", cap["label"], stat.stddev)
            results.append(dict(label=cap["label"], size=list(img.size), mean=stat.mean, stddev=stat.stddev, sha256=cap["sha256"]))
    return results


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("repo", "editor", "mcp", "output"):
        parser.add_argument("--" + name, required=True, type=Path)
    args = parser.parse_args()
    repo, output = args.repo.resolve(), args.output.resolve()
    assert output.is_relative_to(Path("F:/AiluEngine/TestArtifacts/game-creation-toolkit/m6").resolve())
    sys.path.insert(0, str(repo / "Tools/GameCreation"))
    sys.path.insert(0, str(repo / "Tools/GameCreation/examples"))
    sys.path.insert(0, str(repo / "Test"))
    from ailu import connect
    from ui_kit.author import Build as BuildParkUi
    from gameplay_kit.author import Build as BuildGameplayKit

    runner = ["dotnet", str(args.mcp.resolve())]
    park_spec = repo / "Tools/GameCreation/examples/playtest/park_playtest.json"
    training_spec = repo / "Tools/GameCreation/examples/playtest/training_playtest.json"

    report = dict(
        result="FAIL",
        editor_sha256=Digest(args.editor),
        engine_sha256=Digest(args.editor.parent / "Engine_d.dll"),
        mcp_sha256=Digest(args.mcp),
        provenance=CaptureGitProvenance(repo, output),
        tool_source_hashes="tool-source-hashes.json",
        desktop_audits=[],
        runs={},
        visual_acceptance="NOT_RUN",
    )
    hashes = {str(path.relative_to(repo)): Digest(path) for path in (repo / "Tools/GameCreation").rglob("*")
              if path.is_file() and "__pycache__" not in path.parts}
    Write(output / "tool-source-hashes.json", hashes)

    park_root = output / "park_fixture"
    park_root.mkdir()
    park_project, park_desc, park_runtime = Fixture(repo, park_root)

    train_root = output / "training_fixture"
    train_root.mkdir()
    train_project, train_desc, train_runtime = Fixture(repo, train_root)

    park_good_source = (repo / "Tools/GameCreation/examples/ui_kit/park.lua").read_text(encoding="utf-8-sig")
    park_bad_source = park_good_source.replace("self._grid:confirm(x, z, 25, function(cell_x, cell_z)",
                                               "self._grid:confirm(x, z, 35, function(cell_x, cell_z)")
    assert park_bad_source != park_good_source, "Fault injection did not alter park.lua"
    frozen_park_hash = None

    def ExerciseParkSession1():
        nonlocal frozen_park_hash
        AuditHidden(park_project, "park_author_start", report["desktop_audits"])
        with connect(project=park_project, runner=runner, allow_write=True, trace_path=output / "park_author.trace.jsonl") as game:
            report["park_authored"] = BuildParkUi(game, repo)

        rc, cli_green1 = RunCli(repo, park_project, runner, ["playtest", str(park_spec), "--output", str(output / "park_green_1")],
                                output / "cli_park_green_1")
        assert rc == 0 and cli_green1["ok"] and cli_green1["result"]["passed"], (rc, cli_green1)
        green1 = cli_green1["result"]
        frozen_park_hash = green1["spec_hash"]
        assert len(green1["captures"]) == 4, green1["captures"]
        report["runs"]["park_green_1"] = dict(
            status=green1["status"],
            spec_hash=frozen_park_hash,
            steps=green1["steps_completed"],
            elapsed=green1["elapsed_seconds"],
            sps=green1["steps_per_second"],
            rpc_calls=green1["rpc_calls"],
            input_sources=green1["input_sources"],
            cleanup=green1["cleanup"],
            images=CheckImages(green1["captures"]),
        )
        AuditHidden(park_project, "park_green_1_done", report["desktop_audits"])

        # Inject controlled fee bug via M2 ScriptUpdate without touching playtest spec oracle/hash.
        with connect(project=park_project, runner=runner, allow_write=True, trace_path=output / "park_fault.trace.jsonl") as game:
            st = game.ScriptStatus("project://Scripts/Controller.alasset")
            game.ScriptUpdate("project://Scripts/Controller.alasset", park_bad_source, st["source_hash"],
                              expected_asset_guid=st["asset_guid"])

        rc_red, cli_red = RunCli(repo, park_project, runner, ["playtest", str(park_spec), "--output", str(output / "park_red")],
                                 output / "cli_park_red")
        assert rc_red == 1 and not cli_red["ok"] and not cli_red["result"]["passed"], (rc_red, cli_red)
        red = cli_red["result"]
        assert red["spec_hash"] == frozen_park_hash, "Spec hash changed during red run"
        assert red["last_passed_checkpoint"] == "initial", red
        assert red["first_failure"]["checkpoint_id"] == "build_1", red["first_failure"]
        assert red["first_failure"]["actual"]["balance"] == 65, red["first_failure"]
        assert not red["cleanup"]["active_run_residual"] and red["cleanup"]["edit_revision_preserved"], red["cleanup"]
        report["runs"]["park_red"] = dict(
            status=red["status"],
            spec_hash=red["spec_hash"],
            last_passed_checkpoint=red["last_passed_checkpoint"],
            first_failure=red["first_failure"],
            elapsed=red["elapsed_seconds"],
            cleanup=red["cleanup"],
        )

        # Agent-style repair: inspect script status & repair via M2 ScriptUpdate, keep spec frozen.
        with connect(project=park_project, runner=runner, allow_write=True, trace_path=output / "park_repair.trace.jsonl") as game:
            st = game.ScriptStatus("project://Scripts/Controller.alasset")
            game.ScriptUpdate("project://Scripts/Controller.alasset", park_good_source, st["source_hash"],
                              expected_asset_guid=st["asset_guid"])

        rc_green2, cli_green2 = RunCli(repo, park_project, runner, ["playtest", str(park_spec), "--output", str(output / "park_green_2")],
                                       output / "cli_park_green_2")
        assert rc_green2 == 0 and cli_green2["ok"] and cli_green2["result"]["passed"], (rc_green2, cli_green2)
        green2 = cli_green2["result"]
        assert green2["spec_hash"] == frozen_park_hash
        report["runs"]["park_green_2"] = dict(
            status=green2["status"],
            spec_hash=green2["spec_hash"],
            steps=green2["steps_completed"],
            elapsed=green2["elapsed_seconds"],
            sps=green2["steps_per_second"],
            rpc_calls=green2["rpc_calls"],
            cleanup=green2["cleanup"],
            images=CheckImages(green2["captures"]),
        )

        # Verify mid-run failure / max_steps failure leaves zero residual active run or harness input.
        fail_spec = dict(
            version=1, id="m6_fail_cleanup_probe", scene="project://Scenes/Main.almap",
            seed=1, fixed_delta=1 / 60, max_steps=10, wall_timeout=30.0, observe_domains=["ui"],
            actions=[{"name": "ProbeOnly", "type": "button"}],
            inputs=[{"step": 1, "name": "ProbeOnly", "value": {"type": "button", "value": True}, "hold_steps": 2}],
            checkpoints=[{"id": "will_fail", "step": 4, "assert": [{"kind": "ui_text", "widget_asset": "project://UI/ParkDashboard.alasset",
                                                                      "element_name": "BalanceText", "equals": "IMPOSSIBLE"}]}],
        )
        fail_spec_path = output / "fail_cleanup_spec.json"
        Write(fail_spec_path, fail_spec)
        rc_fail, cli_fail = RunCli(repo, park_project, runner, ["playtest", str(fail_spec_path), "--output", str(output / "fail_cleanup")],
                                   output / "cli_fail_cleanup")
        assert rc_fail == 1 and not cli_fail["result"]["passed"]
        assert not cli_fail["result"]["cleanup"]["active_run_residual"]
        assert not cli_fail["result"]["cleanup"]["play_mode_residual"]
        assert cli_fail["result"]["cleanup"]["edit_revision_preserved"]
        report["runs"]["fail_cleanup"] = cli_fail["result"]["cleanup"]

        # Confirm a subsequent run can declare a distinct action map without residual GameplayHarness context.
        post_fail_spec = dict(
            version=1, id="m6_post_fail_verify", scene="project://Scenes/Main.almap",
            seed=1, fixed_delta=1 / 60, max_steps=6, wall_timeout=30.0, observe_domains=["ui"],
            actions=[{"name": "PostFailAction", "type": "button"}],
            inputs=[{"step": 1, "name": "PostFailAction", "value": {"type": "button", "value": True}, "hold_steps": 1}],
            checkpoints=[{"id": "ok", "step": 2, "assert": [{"kind": "scene_error_count", "max": 0}]}],
        )
        post_fail_spec_path = output / "post_fail_spec.json"
        Write(post_fail_spec_path, post_fail_spec)
        rc_post, cli_post = RunCli(repo, park_project, runner, ["playtest", str(post_fail_spec_path), "--output", str(output / "post_fail_verify")],
                                   output / "cli_post_fail_verify")
        assert rc_post == 0 and cli_post["ok"] and cli_post["result"]["passed"], (rc_post, cli_post)
        report["runs"]["post_fail_verify"] = dict(status=cli_post["result"]["status"], cleanup=cli_post["result"]["cleanup"])
        AuditHidden(park_project, "park_session1_end", report["desktop_audits"])

    def ExerciseParkReopen():
        AuditHidden(park_project, "park_reopen_start", report["desktop_audits"])
        rc_reopen, cli_reopen = RunCli(repo, park_project, runner, ["playtest", str(park_spec), "--output", str(output / "park_reopen")],
                                       output / "cli_park_reopen")
        assert rc_reopen == 0 and cli_reopen["ok"] and cli_reopen["result"]["passed"], (rc_reopen, cli_reopen)
        reopen = cli_reopen["result"]
        assert reopen["spec_hash"] == frozen_park_hash
        green1_report = json.loads((output / "park_green_1/report.json").read_text(encoding="utf-8"))
        assert [c["id"] for c in reopen["checkpoints"]] == [c["id"] for c in green1_report["checkpoints"]]
        assert [c["last_event"]["payload"] for c in reopen["checkpoints"]] == [c["last_event"]["payload"] for c in green1_report["checkpoints"]]
        report["runs"]["park_reopen"] = dict(
            status=reopen["status"],
            spec_hash=reopen["spec_hash"],
            steps=reopen["steps_completed"],
            elapsed=reopen["elapsed_seconds"],
            sps=reopen["steps_per_second"],
            rpc_calls=reopen["rpc_calls"],
            cleanup=reopen["cleanup"],
            images=CheckImages(reopen["captures"]),
        )
        AuditHidden(park_project, "park_reopen_end", report["desktop_audits"])

    def ExerciseTraining():
        AuditHidden(train_project, "training_start", report["desktop_audits"])
        with connect(project=train_project, runner=runner, allow_write=True, trace_path=output / "training_author.trace.jsonl") as game:
            report["training_authored"] = BuildGameplayKit(game, repo, "training")
        rc, cli_train = RunCli(repo, train_project, runner, ["playtest", str(training_spec), "--output", str(output / "training_green")],
                               output / "cli_training_green")
        assert rc == 0 and cli_train["ok"] and cli_train["result"]["passed"], (rc, cli_train)
        train = cli_train["result"]
        assert len(train["captures"]) == 3, train["captures"]
        assert train["input_sources"]["harness_action_override_count"] == 5
        report["runs"]["training_green"] = dict(
            status=train["status"],
            spec_hash=train["spec_hash"],
            steps=train["steps_completed"],
            elapsed=train["elapsed_seconds"],
            sps=train["steps_per_second"],
            rpc_calls=train["rpc_calls"],
            input_sources=train["input_sources"],
            cleanup=train["cleanup"],
            images=CheckImages(train["captures"]),
        )
        AuditHidden(train_project, "training_end", report["desktop_audits"])

    try:
        RunEditor(args.editor, park_desc, park_runtime, True, "park_session1", output, ExerciseParkSession1)
        RunEditor(args.editor, park_desc, park_runtime, True, "park_reopen", output, ExerciseParkReopen)
        RunEditor(args.editor, train_desc, train_runtime, True, "training", output, ExerciseTraining)
        report["result"] = "AUTOMATED_PASS_VISUAL_REVIEW_REQUIRED"
    except BaseException:
        report["error"] = traceback.format_exc()
        raise
    finally:
        Write(output / "report.json", report)


if __name__ == "__main__":
    Main()
