"""Task-private stdin MCP client for S1 live acceptance; not an Engine/runtime API."""
import argparse
import json
import hashlib
import os
import time
from pathlib import Path
import queue
import re
import subprocess
import sys
import threading

sys.dont_write_bytecode = True

parser = argparse.ArgumentParser()
parser.add_argument("--manifest", required=True)
parser.add_argument("--run", required=True)
parser.add_argument("--placement-checks", action="store_true")
parser.add_argument("--observation-checks", action="store_true")
parser.add_argument("--identity-checks", action="store_true")
parser.add_argument("--character-checks", action="store_true")
parser.add_argument("--character-cold-checks", action="store_true")
parser.add_argument("--baseline-oracle")
args = parser.parse_args()
manifest = json.loads(Path(args.manifest).read_text(encoding="utf-8-sig"))
run = Path(args.run).resolve()
if Path(__file__).resolve().parent.parent != Path(manifest["worktree"]).resolve() or not run.is_relative_to(Path(manifest["tests"]).resolve()):
    raise RuntimeError("Use only the own native-physics worktree and manifest.tests")
ready = json.loads((run / "ready.json").read_text(encoding="utf-8-sig"))
session = json.loads((Path(manifest["project"]) / ".ailu/editor_session.json").read_text(encoding="utf-8-sig"))
if ready["editor_pid"] != session["pid"] or ready["session_id"] != session["session_id"] or ready["pipe_name"] != session["pipe_name"]:
    raise RuntimeError("Live PID/session/pipe does not match the launcher owned by this run")
if Path(session["project_path"]).resolve() != Path(manifest["project"]).resolve():
    raise RuntimeError("Wrong MCP project")
output = queue.Queue()
stderr_file = (run / ("mcp-%s.stderr.log" % time.time_ns())).open("w", encoding="utf-8")
environment = os.environ.copy()
for name, directory in [("TEMP", "temp"), ("TMP", "temp"), ("DOTNET_CLI_HOME", "dotnet-home"), ("NUGET_PACKAGES", "nuget")]:
    environment[name] = str(Path(manifest["tests"]) / directory)
process = subprocess.Popen(["dotnet", str(Path(manifest["binaries"]) / "mcp/AiluMcpServer.dll"), "--project", manifest["project"]],
    cwd=manifest["runtime"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=stderr_file, text=True, encoding="utf-8", bufsize=1,
    creationflags=subprocess.CREATE_NO_WINDOW, env=environment)
def Receive():
    for line in process.stdout:
        output.put(line)
    output.put(None)
threading.Thread(target=Receive, daemon=True).start()
request_id = max([int(match.group(1)) for path in run.glob("mcp-*.json") if (match := re.match(r"mcp-(\d+)-", path.name))] or [0])
receipt = {"project": manifest["project"], "editor_pid": session["pid"], "session_id": session["session_id"], "mcp_pid": process.pid,
    "result": "RUNNING", "forced": False,
    "mcp_sha256": hashlib.sha256((Path(manifest["binaries"]) / "mcp/AiluMcpServer.dll").read_bytes()).hexdigest()}
def Request(method, parameters=None):
    global request_id
    request_id += 1
    message = {"jsonrpc": "2.0", "id": request_id, "method": method, "params": parameters or {}}
    process.stdin.write(json.dumps(message, ensure_ascii=False) + "\n")
    process.stdin.flush()
    line = output.get(timeout=45)
    if not line:
        raise RuntimeError("Private MCP server closed stdout")
    response = json.loads(line)
    path = run / ("mcp-%03d-%s.json" % (request_id, method.replace("/", "_")))
    path.write_text(json.dumps({"request": message, "response": response}, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    if response.get("id") != request_id:
        raise RuntimeError("MCP request identity mismatch")
    result = response.get("result", response)
    if method == "tools/list":
        physics_tools = [item["name"] for item in result.get("tools", []) if item["name"].startswith("physics.")]
        displayed = {"tool_count": len(result.get("tools", [])), "physics_tools": physics_tools}
    elif method == "tools/call" and (parameters or {}).get("name") == "automation.list_methods":
        content = result.get("content", [])
        data = json.loads(content[0]["text"]) if content else {}
        displayed = {"schema_version": data.get("schema_version"), "method_count": len(data.get("methods", []))}
    elif method == "tools/call" and len(result.get("content", [])) == 1 and result["content"][0].get("type") == "text":
        value = result["content"][0]["text"]
        try:
            value = json.loads(value)
        except (ValueError, TypeError):
            pass
        displayed = {"isError": result.get("isError", False), "data": value}
    else:
        displayed = result
    rendered = json.dumps(displayed, ensure_ascii=False)
    print("RESPONSE %s %s %s" % (request_id, path.name, rendered[:16000]), flush=True)
    return result
try:
    Request("initialize", {"protocolVersion": "2024-11-05", "capabilities": {}, "clientInfo": {"name": "s1-physics-owner-acceptance", "version": "1"}})
    process.stdin.write('{"jsonrpc":"2.0","method":"notifications/initialized"}\n')
    process.stdin.flush()
    Request("tools/list")
    Request("tools/call", {"name": "automation.list_methods", "arguments": {}})
    Request("tools/call", {"name": "editor.get_state", "arguments": {}})
    if args.placement_checks:
        from PhysicsAuthoringPlacementChecks import RunPlacementChecks
        if not args.baseline_oracle:
            raise RuntimeError("Placement checks require the saved four-actor oracle")
        baseline_oracle = Path(args.baseline_oracle).resolve()
        if not baseline_oracle.is_relative_to(Path(manifest["tests"]).resolve()):
            raise RuntimeError("Baseline oracle must belong to this task")
        RunPlacementChecks(Request, run, baseline_oracle)
    if args.observation_checks:
        from PhysicsObservationMcpChecks import RunObservationChecks
        RunObservationChecks(Request, run, manifest)
    if args.identity_checks:
        from PhysicsObservationIdentityChecks import RunIdentityChecks
        RunIdentityChecks(Request, run, manifest)
    if args.character_checks or args.character_cold_checks:
        from PhysicsCharacterMcpChecks import RunCharacterChecks
        if args.character_checks and args.character_cold_checks:
            raise RuntimeError("Use separate real Editor processes for authoring and cold checks")
        baseline = None
        if args.character_cold_checks:
            if not args.baseline_oracle:
                raise RuntimeError("Cold character checks require the primary character oracle")
            baseline = Path(args.baseline_oracle).resolve()
            if not baseline.is_relative_to(Path(manifest["tests"]).resolve()):
                raise RuntimeError("Character oracle must belong to this task")
        RunCharacterChecks(Request, run, manifest, baseline)
    print("READY private MCP; send standard {method,params} JSON, or __STOP_MCP__ for this client's normal teardown", flush=True)
    for line in sys.stdin:
        if line.strip() == "__STOP_MCP__":
            break
        if not line.strip():
            continue
        try:
            if line.startswith("@"):
                path = Path(line[1:].strip()).resolve()
                if not path.is_relative_to(run):
                    raise RuntimeError("Request files must remain under this exact live-run evidence root")
                command = json.loads(path.read_text(encoding="utf-8-sig"))
            else:
                command = json.loads(line)
            for item in command if isinstance(command, list) else [command]:
                Request(item["method"], item.get("params", {}))
        except Exception as error:
            print("CLIENT_REQUEST_ERROR " + str(error), flush=True)
    receipt["result"] = "CLOSED"
except Exception as error:
    receipt.update({"result": "FAIL", "error": str(error)})
    raise
finally:
    process.stdin.close()
    try:
        process.wait(timeout=5)
    except subprocess.TimeoutExpired:
        process.kill()
        process.wait()
        receipt["forced"] = True
    receipt["mcp_exit_code"] = process.returncode
    teardown_failed = receipt["forced"] or process.returncode != 0
    if teardown_failed:
        receipt["result"] = "FAIL"
    (run / ("mcp-lifecycle-%s.json" % process.pid)).write_text(json.dumps(receipt, indent=2) + "\n", encoding="utf-8")
    stderr_file.close()
    if teardown_failed:
        raise RuntimeError("Private MCP did not exit normally; see lifecycle receipt")
