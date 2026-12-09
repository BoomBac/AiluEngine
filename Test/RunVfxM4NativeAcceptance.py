#!/usr/bin/env python3
"""Attach to a caller-owned PRIVATE HiddenCompat M4 hold fixture; never launch/close an Editor.

Win32 PostMessage supplies synthetic native input. Only the selected hidden HWND is temporarily
repositioned under the stationary cursor, then restored, to match UILayer GetCursorPos routing.
No foreground, visibility, cursor or global keyboard state is changed. A moving user cursor aborts
the native route. This is synthetic native routing evidence, not physical mouse acceptance;
RPC fallback and PNG transport remain separately labeled.

Example (run only after the parent launches its private --vfx-editor-lifecycle-hold fixture):
  python Test/RunVfxM4NativeAcceptance.py --session F:/.../project/.ailu/editor_session.json \
      --report F:/.../lifecycle/report.json --expected-pid 1234 --expected-editor F:/.../Editor.exe \
      --output F:/AiluEngine/TestArtifacts/VFX/M4-20261207/native-01
"""
from __future__ import annotations

import argparse
import ctypes
from ctypes import wintypes
import hashlib
import json
import os
from pathlib import Path
import sys
import time
import traceback

sys.dont_write_bytecode = True
os.environ.setdefault("PYTHONDONTWRITEBYTECODE", "1")
from RunVfxM3Acceptance import RpcClient, capture_times, process_image_path, write_json

ARTIFACT_ROOT = Path("F:/AiluEngine/TestArtifacts")
ROOT = Path(__file__).resolve().parents[1]


class Blocked(RuntimeError):
    pass


def require(value, message):
    if not value:
        raise AssertionError(message)


def inside(path, parent):
    try:
        path.resolve().relative_to(parent.resolve())
        return True
    except ValueError:
        return False


def canonical_body(value):
    return json.dumps(value["vfx"], sort_keys=True, separators=(",", ":"))


def analyze_png(path):
    from PIL import Image, ImageStat
    blob = path.read_bytes()
    require(blob.startswith(b"\x89PNG\r\n\x1a\n"), "capture is not a PNG: " + str(path))
    with Image.open(path) as image:
        image.load()
        pixels = image.convert("RGB")
        stats = ImageStat.Stat(pixels)
        return dict(path=str(path), sha256=hashlib.sha256(blob).hexdigest(), size=list(image.size),
                    mean=stats.mean, stddev=stats.stddev, extrema=pixels.getextrema(),
                    evidence="Decoded real pixels only; root image inspection still required")


class Driver:
    def __init__(self, args):
        self.args = args
        self.output = args.output.resolve()
        self.session_path = args.session.resolve()
        self.lifecycle_path = args.report.resolve()
        require(os.name == "nt", "Windows is required")
        require(inside(self.output, ARTIFACT_ROOT) and self.output != ARTIFACT_ROOT.resolve(), "output must be under TestArtifacts")
        require(not self.output.exists(), "output must be a fresh directory; failures are never overwritten")
        require(inside(self.session_path, ARTIFACT_ROOT) and inside(self.lifecycle_path, ARTIFACT_ROOT), "private fixture files must be under TestArtifacts")
        self.session = json.loads(self.session_path.read_text(encoding="utf-8-sig"))
        self.lifecycle = json.loads(self.lifecycle_path.read_text(encoding="utf-8-sig"))
        self.pid = int(self.session["pid"])
        require(self.pid == args.expected_pid, "session PID does not equal explicitly selected caller-owned PID")
        self.project = Path(self.session["project_path"]).resolve()
        require(inside(self.project, ARTIFACT_ROOT), "project is not an isolated TestArtifacts fixture")
        require(self.session_path.parent.parent == self.project, "session location does not match its project root")
        require(self.lifecycle.get("hold") is True and self.lifecycle.get("workspace") is True,
                "report must describe a live VFX M4 workspace hold fixture")
        self.asset_guid = self.lifecycle.get("asset_guid")
        require(isinstance(self.asset_guid, str) and len(self.asset_guid) == 36, "report does not identify its real VFX asset")
        self.executable = args.expected_editor.resolve()
        require(process_image_path(self.pid) == self.executable, "selected PID image does not match expected Editor")
        self.output.mkdir(parents=True)
        self.user = ctypes.WinDLL("user32", use_last_error=True)
        self.kernel = ctypes.WinDLL("kernel32", use_last_error=True)
        self.api()
        self.process = self.kernel.OpenProcess(0x1000, False, self.pid)
        require(bool(self.process), "cannot pin private Editor process")
        self.created = self.creation_time()
        self.rpc_client = RpcClient(str(self.session["pipe_name"]), args.ipc_root.resolve(), self.output / "rpc.jsonl")
        self.report = dict(status="RUNNING", pid=self.pid, executable=str(self.executable), project=str(self.project),
                           session=self.session, lifecycle_report=str(self.lifecycle_path), asset_guid=self.asset_guid,
                           native_input="NOT_RUN", physical_mouse="NOT_RUN", visual_review="REQUIRES_ROOT_IMAGE_INSPECTION",
                           checks=[], captures={}, actions=[], limitations=[
                               "Synthetic PostMessage routing with temporary hidden-HWND position restoration; no SendInput/SetCursorPos/foreground/ShowWindow calls.",
                               "UILayer reads GetCursorPos for buttons; each click temporarily aligns only the hidden host and aborts if the user cursor moves.",
                               "PNG decoding/statistics do not certify layout, control states, artistic quality or physical input.",
                               "The caller owns this process and must close only its own PID; this attaching client never closes any process."])
        self.original_theme = None
        self.preview_sessions = []
        self.guard()

    def api(self):
        signatures = [(self.user, "GetWindowThreadProcessId", [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)], wintypes.DWORD),
                      (self.user, "IsWindow", [wintypes.HWND], wintypes.BOOL),
                      (self.user, "IsWindowVisible", [wintypes.HWND], wintypes.BOOL),
                      (self.user, "GetClientRect", [wintypes.HWND, ctypes.POINTER(wintypes.RECT)], wintypes.BOOL),
                      (self.user, "GetWindowRect", [wintypes.HWND, ctypes.POINTER(wintypes.RECT)], wintypes.BOOL),
                      (self.user, "ClientToScreen", [wintypes.HWND, ctypes.POINTER(wintypes.POINT)], wintypes.BOOL),
                      (self.user, "SetWindowPos", [wintypes.HWND, wintypes.HWND, ctypes.c_int, ctypes.c_int,
                                                  ctypes.c_int, ctypes.c_int, wintypes.UINT], wintypes.BOOL),
                      (self.user, "GetCursorPos", [ctypes.POINTER(wintypes.POINT)], wintypes.BOOL),
                      (self.user, "GetForegroundWindow", [], wintypes.HWND),
                      (self.user, "PostMessageW", [wintypes.HWND, wintypes.UINT, ctypes.c_size_t, ctypes.c_ssize_t], wintypes.BOOL),
                      (self.kernel, "OpenProcess", [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD], wintypes.HANDLE),
                      (self.kernel, "GetProcessTimes", [wintypes.HANDLE] + [ctypes.POINTER(wintypes.FILETIME)] * 4, wintypes.BOOL),
                      (self.kernel, "GetExitCodeProcess", [wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD)], wintypes.BOOL),
                      (self.kernel, "CloseHandle", [wintypes.HANDLE], wintypes.BOOL)]
        for library, name, parameters, result in signatures:
            function = getattr(library, name)
            function.argtypes, function.restype = parameters, result

    def creation_time(self):
        values = [wintypes.FILETIME() for _ in range(4)]
        require(self.kernel.GetProcessTimes(self.process, *(ctypes.byref(item) for item in values)), "cannot read process creation token")
        return values[0].dwHighDateTime * 2**32 + values[0].dwLowDateTime

    def guard(self):
        current = json.loads(self.session_path.read_text(encoding="utf-8-sig"))
        require(all(current.get(key) == self.session.get(key) for key in ("pid", "session_id", "pipe_name", "project_path")), "selected session changed")
        code = wintypes.DWORD()
        require(self.kernel.GetExitCodeProcess(self.process, ctypes.byref(code)) and code.value == 259,
                "caller-owned Editor exited")
        require(self.creation_time() == self.created, "process creation token changed")

    def rpc(self, method, arguments=None):
        self.guard()
        if method in ("editor.undo", "editor.redo"):
            response = self.rpc_client._invoke(self.rpc_client._pipe_name, method, arguments or {}, 30000)
            write_json(self.output / (method.replace(".", "-") + ".json"), response)
            require(response.get("connected") and response.get("reason") is None,
                    "RPC command failed: " + method + ": " + str(response))
            return response.get("result")
        return self.rpc_client.call(method, arguments)

    def save(self):
        write_json(self.output / "result.json", self.report)

    def wait(self, predicate, message, seconds=12):
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            self.guard()
            value = predicate()
            if value:
                return value
            time.sleep(.15)
        raise AssertionError("Timed out: " + message)

    def chrome(self, label=None):
        value = self.rpc("editor.chrome")
        if label:
            write_json(self.output / (label + ".chrome.json"), value)
        return value

    def entries(self, name=None):
        found = []
        for widget in self.chrome().get("widgets", []):
            for element in widget.get("elements", []):
                if name is None or element.get("name") == name:
                    found.append(dict(element, hwnd=int(widget.get("native_handle", "0")), widget_name=widget.get("name")))
        return found

    def element(self, name, enabled=True):
        items = self.entries(name)
        items = [item for item in items if item.get("enabled", True) or not enabled]
        valid = []
        for item in items:
            hwnd = item["hwnd"]
            owner = wintypes.DWORD()
            self.user.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
            require(owner.value == self.pid and self.user.IsWindow(hwnd), "native widget host does not belong to selected PID")
            require(not self.user.IsWindowVisible(hwnd), "native fixture host is visible; client only permits HiddenCompat windows")
            rect = wintypes.RECT()
            self.user.GetClientRect(hwnd, ctypes.byref(rect))
            x, y, width, height = item.get("rect", [0, 0, 0, 0])
            if width > 2 and height > 2 and 0 <= x + width / 2 < rect.right and 0 <= y + height / 2 < rect.bottom:
                valid.append(item)
        if len(valid) != 1:
            raise Blocked("Expected one arranged, visible-in-client native control: " + name + "; matches=" + str(len(valid)))
        return valid[0]

    def post(self, hwnd, message, wparam=0, lparam=0, label=""):
        self.guard()
        owner = wintypes.DWORD()
        self.user.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
        require(owner.value == self.pid, "refusing native message to another PID")
        require(not self.user.IsWindowVisible(hwnd), "refusing to interact with a visible host")
        require(self.user.PostMessageW(hwnd, message, wparam, lparam), "PostMessage failed")
        self.report["actions"].append(dict(hwnd=hwnd, message=hex(message), wparam=wparam, lparam=lparam, label=label))
        self.save()

    def click(self, name):
        element = self.element(name)
        hwnd = element["hwnd"]
        x, y, width, height = element["rect"]
        x, y = round(x + width / 2), round(y + height / 2)
        rect, origin, cursor = wintypes.RECT(), wintypes.POINT(), wintypes.POINT()
        require(self.user.GetWindowRect(hwnd, ctypes.byref(rect)), "cannot save hidden host position")
        require(self.user.ClientToScreen(hwnd, ctypes.byref(origin)), "cannot locate hidden client origin")
        require(self.user.GetCursorPos(ctypes.byref(cursor)), "cannot sample stationary user cursor")
        foreground = self.user.GetForegroundWindow()
        flags = 0x0015  # SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE; never SHOWWINDOW.
        packed = (x & 0xffff) | ((y & 0xffff) << 16)
        try:
            require(self.user.SetWindowPos(hwnd, None, rect.left + cursor.x - x - origin.x,
                                           rect.top + cursor.y - y - origin.y, 0, 0, flags), "cannot align hidden host")
            self.post(hwnd, 0x0200, 0, packed, name + ":move")
            time.sleep(.08)
            current = wintypes.POINT()
            self.user.GetCursorPos(ctypes.byref(current))
            if (current.x, current.y) != (cursor.x, cursor.y):
                raise Blocked("User cursor moved during hidden-host alignment; native route stopped")
            # Route down/up together, before any intervening frame/cursor change.
            self.post(hwnd, 0x0201, 1, packed, name + ":down")
            self.post(hwnd, 0x0202, 0, packed, name + ":up")
            time.sleep(.12)
        finally:
            require(self.user.SetWindowPos(hwnd, None, rect.left, rect.top, 0, 0, flags), "cannot restore hidden host position")
            require(not self.user.IsWindowVisible(hwnd), "hidden host became visible")
            require(self.user.GetForegroundWindow() == foreground, "foreground changed during hidden native click")
            restored = wintypes.RECT()
            self.user.GetWindowRect(hwnd, ctypes.byref(restored))
            require((restored.left, restored.top) == (rect.left, rect.top), "hidden host position was not restored")
        self.report["actions"].append(dict(label=name + ":hidden-host-restored", hwnd=hwnd,
                                            cursor_sample=[cursor.x, cursor.y], foreground_unchanged=True, visible=False))
        self.save()

    def replace_text(self, name, text):
        before = self.element(name)
        old_text = before.get("input_text")
        require(isinstance(old_text, str), "control is not a real InputBlock: " + name)
        self.click(name)
        try:
            self.wait(lambda: self.element(name).get("focused"), "native input receives focus", 3)
        except AssertionError as error:
            raise Blocked("background text focus unavailable: " + name) from error
        hwnd = before["hwnd"]
        # No Ctrl+A/global keyboard state: walk to end, then delete real content through native key events.
        for key, count in ((0x27, len(old_text) + 2), (0x08, len(old_text))):
            for _ in range(count):
                self.post(hwnd, 0x0100, key, 1, name + ":edit-key")
                self.post(hwnd, 0x0101, key, 0xc0000001, name + ":edit-key-up")
        # Post UTF-16 units directly; no global modifier state or clipboard is used.
        units = text.encode("utf-16-le")
        for offset in range(0, len(units), 2):
            self.post(hwnd, 0x0102, int.from_bytes(units[offset:offset + 2], "little"), 1, name + ":WM_CHAR")
        try:
            self.wait(lambda: self.element(name).get("input_text") == text, "native text equals requested content", 3)
        except AssertionError as error:
            raise Blocked("background WM_CHAR/key route unavailable: " + name) from error

    def inspect(self):
        return self.rpc("asset.inspect", {"asset_guid": self.asset_guid})

    def capture_window(self, label):
        directory = self.output / "captures" / label
        require(not directory.exists(), "capture directory already exists")
        self.rpc("render.capture_window", {"output_directory": str(directory)})
        def ready():
            status = self.rpc("render.capture_status")
            require(status.get("state") not in ("failed", "cancelled"), "window capture failed: " + str(status))
            return status if status.get("state") == "completed" else None
        status = self.wait(ready, "window capture complete", 35)
        paths = sorted(directory.rglob("*.png"))
        require(paths, "window capture transport produced no PNG")
        result = dict(transport=status, images=[analyze_png(path) for path in paths], visual_review="REQUIRES_ROOT_IMAGE_INSPECTION")
        self.report["captures"][label] = result
        self.chrome(label)
        self.save()
        return result

    def check(self, name, callback):
        row = dict(name=name, status="RUNNING")
        self.report["checks"].append(row)
        self.save()
        try:
            row["evidence"] = callback()
            row["status"] = "PASS_SYNTHETIC_NATIVE_ROUTING"
        except Exception as error:
            if isinstance(error, Blocked):
                row.update(status="NOT_TESTED", reason="background click unavailable", error=str(error))
                self.report["native_input"] = "NOT_TESTED: " + str(error) + "; no physical cursor fallback attempted"
                return None
            row.update(status="FAIL", error=str(error))
            raise
        finally:
            self.save()

    def theme_captures(self, suffix):
        for preset in ("Light", "Dark"):
            self.rpc("editor.theme", {"preset": preset})
            self.wait(lambda: self.rpc("editor.theme").get("preset") == preset, "theme applied")
            time.sleep(.35)
            self.capture_window(preset.lower() + "-" + suffix)

    def paused_repaint_frames(self):
        """Read four consecutive real GUI preview outputs; one good screenshot cannot hide slot-dependent loss."""
        from PIL import Image
        initial = self.rpc("test.vfx_editor", {"action": "inspect", "name": "Vfx.Preview"})
        require(initial.get("runtime_available") and initial.get("state") == 2,
                "paused repaint fixture must have a real paused preview")
        evidence = {}
        for preset in ("Light", "Dark"):
            # Arm only after an opposite theme is applied; target theme then wakes exactly the normal settle frames.
            self.rpc("editor.theme", {"preset": "Dark" if preset == "Light" else "Light"})
            time.sleep(.25)
            directory = self.output / "captures" / (preset.lower() + "-paused-repaint")
            self.rpc("render.capture_pass", {"pass_name": "VfxEditorFeedback", "capture_output": False,
                                               "frame_count": 4, "output_directory": str(directory), "file_prefix": "paused"})
            self.rpc("editor.theme", {"preset": preset})
            def complete():
                status = self.rpc("render.capture_status")
                require(status.get("state") not in ("failed", "cancelled"), "paused repaint capture failed: " + str(status))
                return status if status.get("state") == "completed" else None
            status = self.wait(complete, "four paused repaint frames", 25)
            paths = sorted(directory.rglob("*.png"))
            require(len(paths) == 4, "paused repaint must capture all four consecutive outputs")
            frames = []
            for path in paths:
                with Image.open(path) as image:
                    pixels = image.convert("RGB")
                    frames.append((pixels.size, pixels.tobytes()))
                    require(any(high - low > 8 for low, high in pixels.getextrema()),
                            "paused explosion has no visible particles: " + str(path))
            require(all(frame == frames[0] for frame in frames), "same-tick paused output differs across frame slots: " + str(directory))
            current = self.rpc("test.vfx_editor", {"action": "inspect", "name": "Vfx.Preview"})
            require(all(current.get(key) == initial.get(key) for key in ("tick", "actual_time", "asset_revision", "snapshot_revision")),
                    "theme repaint changed simulation or authoring tokens")
            evidence[preset] = dict(status="PASS_FOUR_IDENTICAL_VISIBLE_FRAMES", transport=status,
                                    images=[analyze_png(path) for path in paths], tick=current["tick"],
                                    native_input=False, visual_review="REQUIRES_ROOT_IMAGE_INSPECTION")
            self.report["paused_repaint"] = evidence
            self.save()
        return evidence

    def preview_pixels(self, label="agent-preview"):
        preview = self.rpc("vfx.preview", {"action": "create", "asset_guid": self.asset_guid, "seed": 7,
                                           "resolution": [256, 256], "background": "dark"})
        session = preview["session_id"]
        self.preview_sessions.append(session)
        evidence = capture_times(self.rpc_client, session, [.25, .75], self.output / "captures" / label)
        self.report["captures"][label] = evidence
        self.save()
        return evidence

    def native_workflow(self):
        baseline = self.inspect()
        write_json(self.output / "asset-before.json", baseline)
        self.chrome("before-native-input")
        self.click("Vfx.explosion")
        try:
            self.wait(lambda: bool(self.entries("Vfx.Burst")) and bool(self.entries("Vfx.Smoke")),
                      "native template click creates multi-emitter draft", 3)
        except (AssertionError, Blocked) as error:
            self.chrome("blocked-template-click")
            write_json(self.output / "asset-after-click-probe.json", self.inspect())
            raise Blocked("BLOCKED_NATIVE_CLICK_ROUTE: posted button messages did not activate the arranged explosion template. "
                          "UILayer button coordinates use physical GetCursorPos; this client will not move the user cursor. " + str(error)) from error
        require(canonical_body(self.inspect()) == canonical_body(baseline), "template selection committed before Apply")
        self.capture_window("explosion-draft")
        self.click("Vfx.Apply")
        explosion = self.wait(lambda: (value if len(value["vfx"]["emitters"]) == 3 else None)
                              if (value := self.inspect()) else None, "Apply publishes three emitters")
        self.click("Vfx.Undo")
        self.wait(lambda: canonical_body(self.inspect()) == canonical_body(baseline), "native Undo restores baseline")
        self.click("Vfx.Redo")
        self.wait(lambda: canonical_body(self.inspect()) == canonical_body(explosion), "native Redo restores explosion")
        self.replace_text("Vfx.Field.emitters/0/name", "Native Burst")
        require(canonical_body(self.inspect()) == canonical_body(explosion), "native rename mutated asset before Apply")
        self.click("Vfx.Apply")
        renamed = self.wait(lambda: (value if value["vfx"]["emitters"][0]["name"] == "Native Burst" else None)
                            if (value := self.inspect()) else None, "rename published through shared authoring")
        self.click("Vfx.Duplicate")
        self.click("Vfx.Apply")
        duplicated = self.wait(lambda: (value if len(value["vfx"]["emitters"]) == 4 else None)
                               if (value := self.inspect()) else None, "duplicate publishes a fourth emitter")
        ids = [item["id"] for item in duplicated["vfx"]["emitters"]]
        require(len(set(ids)) == 4, "duplicate reused emitter ID")
        duplicate_id = ids[-1]
        self.click("Vfx.Up")
        self.click("Vfx.Apply")
        moved = self.wait(lambda: (value if value["vfx"]["emitters"][-2]["id"] == duplicate_id else None)
                          if (value := self.inspect()) else None, "reorder moves stable emitter ID")
        self.click("Vfx.Delete")
        self.click("Vfx.Apply")
        self.wait(lambda: len(self.inspect()["vfx"]["emitters"]) == 3, "delete removes selected duplicate")
        self.click("Vfx.Save")
        self.theme_captures("authored")
        self.replace_text("Vfx.Seek", "0.5")
        self.click("Vfx.Pause")
        capture_root = self.project / ".ailu" / "VfxEditorCaptures"
        before = set(capture_root.rglob("*.png")) if capture_root.exists() else set()
        self.click("Vfx.Capture")
        images = self.wait(lambda: sorted(set(capture_root.rglob("*.png")) - before), "GUI preview Capture creates a real PNG", 35)
        self.report["captures"]["gui-preview"] = dict(images=[analyze_png(path) for path in images],
                                                        metadata=[str(path) for path in capture_root.rglob("preview.json")],
                                                        visual_review="REQUIRES_ROOT_IMAGE_INSPECTION")
        final = self.inspect()
        write_json(self.output / "asset-final.json", final)
        self.report["native_input"] = "PASS_SYNTHETIC_POSTMESSAGE_ROUTING_ONLY"
        return dict(before=baseline, explosion=explosion, renamed=renamed, duplicate_ids=ids, reordered=moved, final=final)

    def rpc_business_fallback(self):
        """Reliable business APIs and displayed-widget observations; explicitly no native-input claim."""
        before = self.inspect()
        templates = self.rpc("vfx.describe")["templates"]
        explosion = next(item["vfx"] for item in templates if item["name"] == "explosion")
        operations = [{"op": "remove_emitter", "emitter_id": item["id"]} for item in before["vfx"]["emitters"]]
        operations += [{"op": "add_emitter", "emitter": item} for item in explosion["emitters"]]
        patched = self.rpc("vfx.patch", {"asset_guid": self.asset_guid, "expected_revision": before["revision"],
                                         "expected_snapshot_revision": before["snapshot_revision"], "operations": operations})
        after = self.inspect()
        require(len(after["vfx"]["emitters"]) == 3, "RPC template composition did not publish three emitters")
        self.rpc("editor.undo")
        require(canonical_body(self.inspect()) == canonical_body(before), "RPC Undo did not restore prior canonical body")
        self.rpc("editor.redo")
        require(canonical_body(self.inspect()) == canonical_body(after), "RPC Redo did not restore template body")
        current = self.inspect()
        first_id = current["vfx"]["emitters"][0]["id"]
        renamed = self.rpc("vfx.patch", {"asset_guid": self.asset_guid, "expected_revision": current["revision"],
                                         "expected_snapshot_revision": current["snapshot_revision"],
                                         "operations": [{"op": "set", "emitter_id": first_id, "path": "name", "value": "RPC Burst"}]})
        self.wait(lambda: any(item.get("input_text") == "RPC Burst" for item in self.entries("Vfx.Field.emitters/0/name")),
                  "real editor refreshes RPC publication")
        self.theme_captures("rpc-authored")
        self.preview_pixels("rpc-authored-preview")
        self.report["rpc_business"] = dict(status="PASS_RPC_BUSINESS_AND_WIDGET_OBSERVATION", before=before, template_patch=patched,
                                             rename_patch=renamed, after=self.inspect(), native_input="NOT_TESTED",
                                             visual_review="REQUIRES_ROOT_IMAGE_INSPECTION")
        self.save()

    def run(self):
        error = None
        try:
            self.report["initial_editor_state"] = self.rpc("editor.get_state")
            self.original_theme = self.rpc("editor.theme")
            self.element("Vfx.Apply")
            self.report["initial_asset"] = self.inspect()
            self.theme_captures("baseline")
            self.preview_pixels()
            self.check("multi-emitter template, Apply, Undo/Redo, rename, duplicate/reorder/delete, save and GUI PNG",
                       self.native_workflow)
            if self.report["native_input"].startswith("NOT_TESTED"):
                self.rpc_business_fallback()
                self.report["status"] = "PARTIAL_NATIVE_NOT_TESTED_RPC_AND_PNG_EVIDENCE_READY"
            else:
                self.report["status"] = "PASS_SYNTHETIC_NATIVE_AND_PNG_TRANSPORT_REQUIRES_VISUAL_REVIEW"
            self.paused_repaint_frames()
        except Exception as caught:
            error = caught
            self.report.update(status="BLOCKED_NATIVE_ROUTE" if isinstance(caught, Blocked) else "FAIL", error=str(caught),
                               traceback=traceback.format_exc())
            if isinstance(caught, Blocked):
                self.report["native_input"] = "NOT_TESTED: " + str(error) + "; no physical cursor fallback attempted"
            try:
                self.chrome("failure")
            except Exception as dump_error:
                self.report["failure_chrome_error"] = str(dump_error)
        finally:
            for session in self.preview_sessions:
                try:
                    self.rpc("vfx.preview", {"action": "close", "session_id": session})
                except Exception as cleanup_error:
                    self.report.setdefault("cleanup_errors", []).append(str(cleanup_error))
            if self.original_theme:
                try:
                    self.rpc("editor.theme", {key: self.original_theme[key] for key in ("preset", "ui_path", "style_path")
                                               if key in self.original_theme})
                except Exception as restore_error:
                    self.report["theme_restore_error"] = str(restore_error)
                    self.report["status"] = "FAIL"
            self.report["process_cleanup"] = "Caller-owned process left running; no WM_CLOSE/TerminateProcess issued"
            self.save()
            self.kernel.CloseHandle(self.process)
        if error or self.report["status"] == "FAIL":
            return 2 if isinstance(error, Blocked) else 1
        return 2 if self.report["native_input"].startswith("NOT_TESTED") else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--session", type=Path, required=True)
    parser.add_argument("--report", type=Path, required=True, help="M4 lifecycle report.json containing asset_guid, hold=true, workspace=true")
    parser.add_argument("--expected-pid", type=int, required=True)
    parser.add_argument("--expected-editor", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--ipc-root", type=Path, default=ROOT / "Tools/MemoryDiagnostics")
    args = parser.parse_args()
    try:
        return Driver(args).run()
    except Exception:
        traceback.print_exc()
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
