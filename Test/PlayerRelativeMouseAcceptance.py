"""Packaged Player relative-mouse integration test; ordinary foreground SendInput, read-only production probe observations."""

import sys
sys.dont_write_bytecode = True

import argparse
import ctypes
from ctypes import wintypes
import math
from pathlib import Path
import subprocess
import time
import traceback

from PlayerDeliverySmoke import Fingerprint, PlayerRun, ReadJson, RejectLinks, SaveJson
from PlayerDeliveryE2E import HiddenSources
from PreparePlayerRelativeMouseFixture import kAdaptedLuaSha256, kInputs
from WidgetAuthoringEditorAcceptance import NativeInput


def ValidateInputs(output, source_project):
    RejectLinks(output)
    if output.exists():
        raise ValueError('Choose a fresh --output; existing evidence is never overwritten')
    if not output.resolve().is_relative_to(Path('F:/AiluEngine/TestArtifacts').resolve()):
        raise ValueError('--output must be under F:/AiluEngine/TestArtifacts')
    project = source_project.resolve(strict=True)
    RejectLinks(project)
    actual = {path.relative_to(project).as_posix() for name in ('Assets', 'Config') for path in (project / name).rglob('*') if path.is_file()}
    expected = {name for name in kInputs if name.startswith(('Assets/', 'Config/'))}
    if actual != expected:
        raise ValueError(('Adapted fixture file set changed', actual ^ expected))
    for relative, original_sha in kInputs.items():
        path = project / relative
        RejectLinks(path)
        expected_sha = kAdaptedLuaSha256 if relative == 'Assets/Scripts/Room.lua' else original_sha
        if Fingerprint(path) != expected_sha:
            raise ValueError(('Source project is not the frozen, adapted relative-mouse fixture', relative))
    return kAdaptedLuaSha256


class MouseRun:
    def __init__(self, run, report):
        self.run, self.report = run, report
        self.native = NativeInput(run.pid, report)
        assert int(self.native.handle) == run.window_handle, 'Input HWND differs from the validated production Player'
        self.native.Foreground(resize=False)
        self.taken_over = False
        self.receiver = None
        self._sample_cache = {}
        self.held_keys = set()
        self.held_buttons = set()
        self.checks = report['checks'] = {}
        self.native.user32.GetClipCursor.argtypes = [ctypes.POINTER(wintypes.RECT)]
        self.native.user32.GetCursorInfo.argtypes = [ctypes.c_void_p]
        self.desktop_clip = self.Clip()

    def Guard(self, expected=None):
        expected = self.native.handle if expected is None else expected
        if (self.run.root.parent / 'STOP').exists() or self.native.user32.GetForegroundWindow() != expected:
            self.taken_over = True
            self.ReleaseHeld()
            raise RuntimeError('STOP or unexpected foreground change: no more app input or focus reacquisition')

    def ReleaseHeld(self):
        # Release-only cleanup remains necessary after takeover; never activate a window or send another down/move event.
        pending = [('key', key) for key in sorted(self.held_keys)] + [('mouse', flag) for flag in sorted(self.held_buttons)]
        if not pending:
            return
        for _ in range(3):
            events = []
            for kind, value in pending:
                event = self.native.Input()
                if kind == 'key':
                    event.type = 1
                    event.payload.ki.wVk = value
                    event.payload.ki.dwFlags = 0x0002
                else:
                    event.type = 0
                    event.payload.mi.dwFlags = value
                events.append(event)
            batch = (self.native.Input * len(events))(*events)
            sent = int(self.native.user32.SendInput(len(batch), batch, ctypes.sizeof(self.native.Input)))
            self.report.setdefault('input_release_cleanup', []).append(dict(release_only=True, pending=pending, sent=sent,
                                                                           foreground=int(self.native.user32.GetForegroundWindow() or 0)))
            for kind, value in pending[:sent]:
                (self.held_keys if kind == 'key' else self.held_buttons).discard(value)
            pending = pending[sent:]
            if not pending:
                return
        raise RuntimeError(('OS rejected release-only cleanup; no focus reacquisition was attempted', pending))

    def Check(self, name, condition, evidence):
        self.checks[name] = dict(passed=bool(condition), evidence=evidence)
        SaveJson(self.run.root / 'relative-mouse-report.json', self.report)
        assert condition, (name, evidence)

    def Clip(self):
        rect = wintypes.RECT()
        assert self.native.user32.GetClipCursor(ctypes.byref(rect))
        return [rect.left, rect.top, rect.right, rect.bottom]

    def Cursor(self):
        class CursorInfo(ctypes.Structure):
            _fields_ = [('cbSize', wintypes.DWORD), ('flags', wintypes.DWORD), ('hCursor', wintypes.HANDLE), ('pt', wintypes.POINT)]
        info = CursorInfo()
        info.cbSize = ctypes.sizeof(info)
        assert self.native.user32.GetCursorInfo(ctypes.byref(info))
        return dict(showing=bool(info.flags & 1), screen=[info.pt.x, info.pt.y], clip=self.Clip())

    def EventSamples(self, event_type):
        events = self.run.Events()
        previous, samples = self._sample_cache.get(event_type, (0, []))
        for event in events[previous:]:
            if event.get('type') != event_type:
                continue
            fields = dict(part.split('=', 1) for part in event['payload'].split() if '=' in part)
            sample = {key: (value == 'true' if key in ('active', 'requested', 'ok') else value if key in ('state', 'from') else float(value))
                      for key, value in fields.items()}
            samples.append(sample)
        self._sample_cache[event_type] = (len(events), samples)
        return samples.copy()

    def Samples(self):
        return self.EventSamples('room_qa')

    def Latest(self, predicate=lambda sample: True, after=0, timeout=5, expected=None):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            self.Guard(expected)
            samples = self.Samples()
            if samples and samples[-1]['frame'] > after and predicate(samples[-1]):
                return samples[-1]
            time.sleep(.03)
        raise TimeoutError('No fresh room_qa sample matching checkpoint')

    def Rest(self, seconds=.3, expected=None):
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            self.Guard(expected)
            time.sleep(.02)

    def Tap(self, key):
        try:
            self.Key(key)
            self.Key(key, True)
        finally:
            self.ReleaseHeld()

    def Key(self, key, up=False):
        self.Guard()
        event = self.native.Input()
        event.type = 1
        event.payload.ki.wVk = key
        event.payload.ki.dwFlags = 0x0002 if up else 0
        if not up:
            self.held_keys.add(key)  # Track before SendInput; even a partial/unknown failure requires release cleanup.
        self.native.Send([event])
        if up:
            self.held_keys.discard(key)
        self.Rest(.08)

    def Button(self, up=False):
        self.Guard()
        event = self.native.Input()
        event.type = 0
        event.payload.mi.dwFlags = 0x0004 if up else 0x0002
        if not up:
            self.held_buttons.add(0x0004)
        self.native.Send([event])
        if up:
            self.held_buttons.discard(0x0004)

    def Move(self, dx, dy=0):
        self.Guard()
        event = self.native.Input()
        event.type = 0
        event.payload.mi.dx, event.payload.mi.dy = dx, dy
        event.payload.mi.dwFlags = 0x0001 | 0x2000  # MOVE | MOVE_NOCOALESCE; relative counts, no cursor warps.
        self.native.Send([event])

    def Capture(self, label):
        self.Guard()
        self.report.setdefault('captures', {})[label] = self.run.Capture(label)

    def StartWithMenuMove(self, from_state, label):
        attempts = self.report.setdefault('same_frame_activation_attempts', {}).setdefault(label, [])
        for attempt in range(6):
            self.Guard()
            client = wintypes.RECT()
            assert self.native.user32.GetClientRect(self.native.handle, ctypes.byref(client))
            self.native.Move([client.right * .5, client.bottom * .5, 0, 0])
            self.Rest(.15)
            before = self.Latest(lambda sample: sample['state'] == from_state)
            move = self.native.Input()
            move.type = 0
            move.payload.mi.dx = 40
            move.payload.mi.dwFlags = 0x0001 | 0x2000
            enter = self.native.Input()
            enter.type = 1
            enter.payload.ki.wVk = 0x0D
            try:
                self.Guard()
                self.held_keys.add(0x0D)
                self.native.Send([move, enter])  # One consecutive native batch; telemetry proves actual application-frame coalescing.
                self.Rest(.08)
                self.Key(0x0D, True)
            finally:
                self.ReleaseHeld()
            self.Latest(lambda sample: sample['state'] == 'playing', after=before['frame'])
            transitions = [sample for sample in self.EventSamples('room_relative_transition') if sample['frame'] > before['frame']]
            assert transitions, 'Lua did not observe the native Enter activation'
            transition = transitions[0]
            evidence = dict(attempt=attempt + 1, before=before, transition=transition, native_batch=['relative_move_40', 'enter_down'])
            attempts.append(evidence)
            self.Check(label + '_setter_succeeded', transition['from'] == from_state and transition['ok'] and transition['active']
                       and transition['requested'], evidence)
            if abs(transition['before_x']) > .5 or abs(transition['before_y']) > .5:
                self.Check(label + '_same_frame_delta_cleared', abs(transition['after_x']) < .00001 and abs(transition['after_y']) < .00001,
                           evidence)
                self.Rest(.08)
                first = next(sample for sample in self.Samples() if sample['frame'] == transition['frame'])
                self.Check(label + '_activation_frame_view_stable', abs(first['yaw'] - before['yaw']) < .00001
                           and abs(first['pitch'] - before['pitch']) < .00001, dict(transition=transition, first_frame=first, before=before))
                return
            # Scheduling can separate the batch across frames. Retry via normal menu keys; never substitute an action/state RPC.
            self.Tap(ord('R') if from_state == 'ready' else 0x1B)
            self.Latest(lambda sample: sample['state'] == from_state and not sample['active'])
        self.Check(label + '_same_frame_delta_cleared', False, dict(reason='No nonzero pre-enable delta in six native batches', attempts=attempts))

    def Actions(self):
        ready = self.Latest(lambda sample: sample['state'] == 'ready')
        self.Check('ready_releases', not ready['active'] and not ready['requested'], dict(sample=ready, cursor=self.Cursor()))
        self.Capture('ready')
        self.StartWithMenuMove('ready', 'start')
        self.Latest(lambda sample: sample['state'] == 'playing' and sample['active'] and sample['requested'])
        self.Rest()
        before = self.Latest()
        self.Check('active_hides_and_confines_cursor', not self.Cursor()['showing'] and self.Clip() != self.desktop_clip,
                   dict(sample=before, cursor=self.Cursor()))
        self.Capture('before-turns')
        # Exceed the full virtual desktop width repeatedly and make at least four full same-direction yaw rotations.
        virtual_width = self.native.user32.GetSystemMetrics(78)
        counts = max(12000, virtual_width * 4)
        packets = math.ceil(counts / 120)
        checkpoints = []
        for index in range(packets):
            self.Move(120)
            self.Rest(.015)
            if index % max(1, packets // 8) == 0:
                checkpoints.append(self.Latest())
            if index + 1 in {packets // 4, packets // 2, packets * 3 // 4}:
                self.Rest(.1)
                self.Capture('turn-' + str(index + 1))
        self.Rest()
        after = self.Latest(after=before['frame'])
        observed = after['yaw'] - before['yaw']
        expected = packets * 120 * .0025
        self.Check('same_direction_multiple_turns', observed > math.pi * 8 and abs(observed - expected) < expected * .02,
                   dict(before=before, after=after, expected_radians=expected, actual_radians=observed,
                        total_relative_counts=packets * 120, virtual_desktop_width=virtual_width, checkpoints=checkpoints))
        self.Check('no_edge_stall', all(b['yaw'] > a['yaw'] for a, b in zip(checkpoints, checkpoints[1:])), checkpoints)
        turn_samples = [sample for sample in self.Samples() if before['frame'] < sample['frame'] <= after['frame']]
        raw_total = sum(sample['mx'] for sample in turn_samples)
        self.Check('frame_accumulation_preserves_raw_counts', abs(raw_total - packets * 120) < 1,
                   dict(expected=packets * 120, observed=raw_total, samples=turn_samples))
        self.Move(0, 120)
        self.Rest()
        vertical = self.Latest(after=after['frame'])
        self.Check('vertical_relative_look', abs(vertical['pitch'] - after['pitch'] - .3) < .002,
                   dict(before=after, after=vertical))
        self.Move(0, -120)
        self.Rest()
        self.Capture('after-turns')
        self.Tap(0x1B)
        paused = self.Latest(lambda sample: sample['state'] == 'paused' and not sample['active'] and not sample['requested'])
        self.Rest(.04)  # GetCursorInfo may trail ShowCursor's per-thread state by one desktop refresh.
        cursor = self.Cursor()
        self.Check('escape_releases_to_menu', cursor['showing'] and cursor['clip'] == self.desktop_clip, dict(sample=paused, cursor=cursor))
        self.Capture('paused')
        # Ordinary absolute cursor movement while paused must not change the view or leak into resume.
        self.native.Move([20, 20, 20, 20])
        self.Rest()
        paused_end = self.Latest(after=paused['frame'])
        self.Check('pause_freezes_view', abs(paused_end['yaw'] - paused['yaw']) < .00001, dict(before=paused, after=paused_end))
        self.StartWithMenuMove('paused', 'resume')
        resumed = self.Latest(lambda sample: sample['active'], after=paused_end['frame'])
        self.Rest()
        settled = self.Latest(after=resumed['frame'])
        activation = [sample for sample in self.Samples() if paused_end['frame'] < sample['frame'] <= settled['frame']]
        self.Check('resume_has_no_first_frame_jump', all(abs(sample['yaw'] - paused['yaw']) < .00001 for sample in activation), activation)
        self.FocusSwitch(settled)
        self.Tap(ord('R'))
        restarted = self.Latest(lambda sample: sample['state'] == 'ready' and not sample['active'] and not sample['requested'])
        self.Check('restart_releases_and_resets', abs(restarted['yaw']) < .00001 and self.Cursor()['showing'], restarted)
        self.Tap(0x0D)
        moving = self.Latest(lambda sample: sample['active'])
        try:
            self.Key(ord('D'))
            self.Rest(.4)
            self.Key(ord('D'), True)
        finally:
            self.ReleaseHeld()
        moved = self.Latest(after=moving['frame'])
        self.Check('ordinary_keyboard_movement', moved['x'] - moving['x'] > .5, dict(before=moving, after=moved))
        try:
            self.Button()
            self.Rest(.1)
            self.Button(True)
            self.Rest(.1)
        finally:
            self.ReleaseHeld()
        self.Rest()
        self.Check('ordinary_fire', any(event.get('type') == 'room_notice' and ('SHOT' in event.get('payload', '') or 'HIT' in event.get('payload', ''))
                                       for event in self.run.Events()), 'Native left mouse button produced ordinary gameplay notice')
        self.Capture('ordinary-controls')

    def FocusSwitch(self, before):
        code = 'import tkinter as t; r=t.Tk(); r.title("Ailu Relative Mouse QA Receiver"); r.geometry("440x320+80+80"); r.mainloop()'
        self.receiver = subprocess.Popen([sys.executable, '-c', code], creationflags=subprocess.CREATE_NO_WINDOW)
        receiver_report = {}
        deadline = time.monotonic() + 5
        receiver_input = None
        while time.monotonic() < deadline:
            foreground = self.native.user32.GetForegroundWindow()
            owner = wintypes.DWORD()
            self.native.user32.GetWindowThreadProcessId(foreground, ctypes.byref(owner))
            if owner.value not in (self.run.pid, self.receiver.pid):
                self.taken_over = True
                raise RuntimeError('Unexpected foreground while creating the explicitly owned receiver')
            if (self.run.root.parent / 'STOP').exists():
                self.taken_over = True
                raise RuntimeError('STOP requested during receiver setup')
            try:
                receiver_input = NativeInput(self.receiver.pid, receiver_report)
                break
            except AssertionError:
                time.sleep(.1)
        assert receiver_input is not None, 'Owned no-effect receiver did not expose its window'
        foreground = self.native.user32.GetForegroundWindow()
        assert foreground in (self.native.handle, receiver_input.handle), 'Unexpected foreground before controlled focus transfer'
        receiver_input.Foreground(resize=False)
        self.Rest(.4, receiver_input.handle)
        lost = self.Latest(lambda sample: not sample['active'], expected=receiver_input.handle)
        cursor = self.Cursor()
        self.Check('focus_loss_releases_capture', cursor['showing'] and cursor['clip'] == self.desktop_clip, dict(sample=lost, cursor=cursor))
        self.Check('focus_loss_preserves_request', lost['requested'], lost)
        self.Guard(receiver_input.handle)
        self.native.Foreground(resize=False)  # Only return from the explicitly owned receiver, never from an unknown app.
        self.Latest(lambda sample: sample['active'] and sample['requested'], after=lost['frame'])
        self.Rest()
        focused = self.Latest()
        samples = [sample for sample in self.Samples() if lost['frame'] < sample['frame'] <= focused['frame']]
        self.Check('focus_return_no_jump', all(abs(sample['yaw'] - before['yaw']) < .00001 for sample in samples), samples)
        self.receiver.terminate()
        self.receiver.wait(timeout=5)
        self.receiver = None


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('package', 'output', 'verify-tool', 'source-project'):
        parser.add_argument('--' + name, type=Path, required=True)
    parser.add_argument('--desktop-module', action='append', default=[], type=Path)
    args = parser.parse_args()
    # Read-only preflight must finish before HiddenSources renames anything, or any report/cache is written.
    expected_lua = ValidateInputs(args.output, args.source_project)
    report = dict(status='FAIL', scope='Standard packaged Player; native synthetic SendInput; no gameplay mutation or fixed-step override',
                  physical_mouse_tested=False, visual_review='PENDING', source_project=str(args.source_project), checks={})
    run = driver = None
    try:
        with HiddenSources(args.source_project, report) as hidden:
            run = PlayerRun(args.package, args.output, args.verify_tool, 'project://Scenes/Room.almap', hidden, desktop_modules=args.desktop_module)
            try:
                run.PrepareRun()
                manifest = ReadJson(run.runtime_directory / run.config['manifest'])
                asset = next(asset for asset in manifest['assets'] if asset['logicalPath'] == 'project://Scripts/Room.alasset')
                document_path = (run.runtime_directory / run.config['manifest']).parent / asset['payload']
                packaged_lua = document_path.parent / ReadJson(document_path)['_file']
                assert Fingerprint(packaged_lua) == expected_lua, 'QA package Lua bytes differ from the isolated source project'
                report['lua_sha256'] = expected_lua
                report['first_frame'] = run.Initialize()
                driver = MouseRun(run, report)
                driver.Actions()
                driver.Guard()
                run.Close()  # Production normal-exit request, with capture still active, validates teardown restoration.
                cursor = driver.Cursor()
                driver.Check('exit_restores_desktop_cursor', cursor['showing'] and cursor['clip'] == driver.desktop_clip, cursor)
                errors = []
                prefixes = ('Lua Error [', 'RunFile failed', 'LoadComponentInstance failed', 'hot reload failed', 'Lua script must return a table')
                for path in run.cwd.rglob('*'):
                    if path.is_file() and (path.suffix.lower() == '.log' or path.name == 'FileAppender_log.txt'):
                        for number, line in enumerate(path.read_text(encoding='utf-8-sig', errors='replace').splitlines(), 1):
                            if any(prefix.casefold() in line.casefold() for prefix in prefixes):
                                errors.append(dict(path=str(path), line=number, text=line[:1000]))
                driver.Check('closed_logs_without_lua_errors', not errors, errors)
                report['samples'] = driver.Samples()
                report['status'] = 'PASS'
            finally:
                try:
                    if driver:
                        driver.ReleaseHeld()
                finally:
                    try:
                        if driver and driver.receiver and driver.receiver.poll() is None:
                            driver.receiver.terminate()
                            driver.receiver.wait(timeout=5)
                    finally:
                        run.Cleanup()
                        report['process'] = run.record
    except BaseException:
        report['status'] = 'FAIL'
        report['failure'] = traceback.format_exc()
        raise
    finally:
        if run is not None and run._owns_output:
            SaveJson(args.output / 'relative-mouse-report.json', report)


if __name__ == '__main__':
    Main()
