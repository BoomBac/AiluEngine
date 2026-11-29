"""Observe real 3D preview publication while native drag/wheel input continues in one caller-owned private Editor.

The sampler never moves the cursor, requests repaint, waits for Ready, or changes renderer state during motion.
Pillow captures the guarded native client and its actual preview viewport. Status/PNG observations are bounded by timestamps, not an atomic GPU capture.
"""
import argparse
import ctypes
from ctypes import wintypes
import hashlib
import math
from pathlib import Path
import re
import threading
import time

from GraphicsAnalyzerVolumeAcceptance import VolumeDriver, kMode, kStatus
from GraphicsAnalyzerPreviewLayoutAcceptance import ImageInteriorSanity
from GraphicsAnalyzerAcceptance import Blocked, Inside, WriteJson, kArtifactRoot, kWidget


class VolumeTemporalDriver(VolumeDriver):
    def PublicationState(self):
        chrome = self.Chrome()
        widget = self.Widget(chrome)
        status = self.Element('FrameAnalysis.Preview.Status', widget).get('text', '')
        frame = re.match(r'^(Live|Frozen) \| Frame (\d+) \|', status)
        fit = self.Element('FrameAnalysis.Preview.Fit', widget).get('enabled', True)
        one_to_one = self.Element('FrameAnalysis.Preview.OneToOne', widget).get('enabled', True)
        gain_present = any(element.get('name') == 'FrameAnalysis.Preview.Volume.DensityGain' for element in widget['elements'])
        return dict(unix=time.time(), monotonic=time.monotonic(), status=status, source_frame=int(frame[2]) if frame else None,
                    texture_ready_ui_observed=bool(frame and int(frame[2]) > 0 and fit and one_to_one),
                    readiness_contract='Published-frame status plus Fit/1:1 availability; not a direct GPU fence query',
                    fit_enabled=fit, one_to_one_enabled=one_to_one, requested_camera_status=self.Element(kStatus, widget).get('text', ''),
                    selection=self.Element('GraphicsAnalyzer.Selection', widget).get('text', ''), mode=self.ControlText(kMode, widget),
                    channel=self.ControlText('FrameAnalysis.Preview.DisplayMode', widget),
                    density_gain=self.ControlText('FrameAnalysis.Preview.Volume.DensityGain', widget) if gain_present else None,
                    image_rect=self.Element('FrameAnalysis.Preview.Image', widget)['rect'],
                    pane_rect=self.Element('FrameAnalysis.Preview.Pane', widget)['rect'], widget_rect=widget['rect'],
                    hwnd=int(widget['native_handle']))

    def PassivePresented(self, label, state):
        from PIL import ImageGrab, ImageStat
        self.Guard()
        hwnd = state['hwnd']
        if self.WindowPid(hwnd) != self._pid or self._user.GetForegroundWindow() != hwnd:
            raise Blocked('Temporal capture lost the foreground owned native host')
        client, origin = wintypes.RECT(), wintypes.POINT()
        self._user.GetClientRect(hwnd, ctypes.byref(client))
        self._user.ClientToScreen(hwnd, ctypes.byref(origin))
        if min(client.right, client.bottom) <= 16:
            raise Blocked('Temporal capture has no visible native client')
        for x in range(5):
            for y in range(5):
                point = wintypes.POINT(origin.x + round((client.right - 1) * x / 4), origin.y + round((client.bottom - 1) * y / 4))
                if self._user.GetAncestor(self._user.WindowFromPoint(point), 2) != hwnd:
                    raise Blocked('Temporal native client is obscured; no other application is moved')
        bbox = [origin.x, origin.y, origin.x + client.right, origin.y + client.bottom]
        started = time.time()
        image = ImageGrab.grab(bbox=tuple(bbox), all_screens=True).convert('RGB')
        captured = time.time()
        path = self._output / (label + '.presented.png')
        if path.exists():
            raise Blocked('Temporal presented filename is not fresh')
        image.save(path)
        rect = state['image_rect']
        box = [round(value * self._scale) for value in (rect[0], rect[1], rect[0] + rect[2], rect[1] + rect[3])]
        if min(box[:2]) < 0 or box[2] > image.width or box[3] > image.height or min(box[2] - box[0], box[3] - box[1]) <= 0:
            raise Blocked('Actual preview viewport is outside the captured native client')
        roi = image.crop(tuple(box))
        roi_path = self._output / (label + '.preview.png')
        roi.save(roi_path)
        extrema = roi.getextrema()
        sanity = ImageInteriorSanity(image)
        evidence = dict(path=str(path), roi_path=str(roi_path), hwnd=hwnd, client_screen_bbox=bbox,
                        grab_started_unix=started, grab_finished_unix=captured, window_sanity=sanity,
                        roi=dict(box=box, size=list(roi.size), channel_extrema=extrema, mean=ImageStat.Stat(roi).mean,
                                 uniform=all(low == high for low, high in extrema), sha256=hashlib.sha256(roi.tobytes()).hexdigest()),
                        visual_review='NOT_RUN; uniform preview ROI is recorded without assuming Fog color or opacity')
        self._report['captures'][label] = evidence
        if sanity['uniform']:
            raise AssertionError('The whole native window interior is uniform; UI presentation evidence is invalid')
        return evidence

    def MotionSeries(self, motion, label):
        baseline = self.Wait(lambda: self.PublicationState() if self.PublicationState()['texture_ready_ui_observed'] else None,
                             'initial published texture before continuous input', self._args.pixel_timeout)
        rect, hwnd = baseline['image_rect'], baseline['hwnd']
        center = [rect[0] + rect[2] * .5, rect[1] + rect[3] * .5]
        unused, x, y, unused_screen = self.Pointer([center[0] - .5, center[1] - .5, 1., 1.], hwnd)
        client, origin = wintypes.RECT(), wintypes.POINT()
        self._user.GetClientRect(hwnd, ctypes.byref(client))
        self._user.ClientToScreen(hwnd, ctypes.byref(origin))
        stop = threading.Event()
        events, failures, samples = [], [], []
        started = time.monotonic()
        result = dict(motion=motion, baseline=baseline, duration_requested=self._args.duration, started_unix=time.time(), samples=samples,
                      sampler_contract='No Ready wait or pointer movement inside active sampling; input thread continues during RPC/PNG capture')
        timeline_path = self._output / (label + '.timeline.json')
        self._report.setdefault('temporal_series', {})[label] = result

        def Move():
            index = 0
            try:
                while not stop.is_set():
                    elapsed = time.monotonic() - started
                    if elapsed >= self._args.duration:
                        break
                    if self._user.GetForegroundWindow() != hwnd:
                        raise Blocked('Continuous input lost the owned foreground host')
                    phase = elapsed / self._args.duration * math.tau
                    px = round((center[0] + min(64., rect[2] * .15) * math.sin(phase * 2.)) * self._scale) if motion == 'drag' else x
                    py = round((center[1] + min(30., rect[3] * .15) * math.sin(phase)) * self._scale) if motion == 'drag' else y
                    if not (0 <= px < client.right and 0 <= py < client.bottom):
                        raise Blocked('Continuous input left the owned client')
                    screen = wintypes.POINT(origin.x + px, origin.y + py)
                    if self._user.GetAncestor(self._user.WindowFromPoint(screen), 2) != hwnd:
                        raise Blocked('Continuous input target became obscured')
                    self._user.SetCursorPos(screen.x, screen.y)
                    if motion == 'drag':
                        self.Message(hwnd, 0x0200, 1, ((py & 65535) << 16) | (px & 65535))
                    else:
                        delta = 120 if index % 4 < 2 else -120
                        self.Message(hwnd, 0x020A, (delta & 65535) << 16, ((screen.y & 65535) << 16) | (screen.x & 65535))
                    events.append(dict(unix=time.time(), elapsed=time.monotonic() - started, index=index, point=[px, py],
                                       wheel_delta=None if motion == 'drag' else delta))
                    index += 1
                    stop.wait(self._args.motion_period_ms / 1000. if motion == 'drag' else self._args.wheel_period_ms / 1000.)
            except Exception as error:
                failures.append(repr(error))

        def Sample(phase):
            before = self.PublicationState()
            event_count = len(events)
            sample_label = label + '-%03d' % len(samples)
            presented = self.PassivePresented(sample_label, before)
            after = self.PublicationState()
            row = dict(index=len(samples), phase=phase, elapsed=time.monotonic() - started, before=before, after=after,
                       event_count_before=event_count, event_count_after=len(events), presented=presented,
                       native_events_during_grab=sum(presented['grab_started_unix'] <= event['unix'] <= presented['grab_finished_unix'] for event in events),
                       geometry_unchanged=before['image_rect'] == after['image_rect'] == baseline['image_rect'] and
                           before['pane_rect'] == after['pane_rect'] == baseline['pane_rect'])
            samples.append(row)
            WriteJson(timeline_path, result)

        if motion == 'drag':
            self.Message(hwnd, 0x0201, 1, ((y & 65535) << 16) | (x & 65535))
        worker = threading.Thread(target=Move, name='owned-editor-native-motion', daemon=True)
        worker.start()
        try:
            while worker.is_alive() and time.monotonic() - started < self._args.duration:
                Sample('button-held' if motion == 'drag' else 'wheel-active')
                if self._args.sample_interval_ms:
                    time.sleep(self._args.sample_interval_ms / 1000.)
        finally:
            stop.set()
            worker.join(timeout=4.)
            if motion == 'drag':
                last = events[-1]['point'] if events else [x, y]
                self.Message(hwnd, 0x0202, 0, ((last[1] & 65535) << 16) | (last[0] & 65535))
            result['events'] = events
            result['input_errors'] = failures
            result['worker_stopped'] = not worker.is_alive()
            WriteJson(timeline_path, result)
        if worker.is_alive() or failures:
            raise Blocked('Continuous input failed or did not stop: ' + repr(failures))
        active = list(samples)
        Sample('immediately-released')
        self.LiveReady()
        Sample('settled-after-release')
        observed = [state for sample in active for state in (sample['before'], sample['after'])]
        frames = [state['source_frame'] for state in observed if state['source_frame'] is not None]
        gaps = [state for state in observed if not state['texture_ready_ui_observed']]
        result['summary'] = dict(active_samples=len(active), native_events=len(events), publication_gaps=len(gaps),
                                 observed_source_frames=frames, distinct_source_frames=len(set(frames)),
                                 nonmonotonic_frames=any(new < old for old, new in zip(frames, frames[1:])),
                                 geometry_changed=any(not sample['geometry_unchanged'] for sample in active),
                                 uniform_roi_samples=sum(sample['presented']['roi']['uniform'] for sample in active),
                                 visual_review='NOT_RUN; inspect motion PNG sequence and ROI, not only settled images')
        WriteJson(timeline_path, result)
        if len(active) < 3 or len(events) < 4:
            raise Blocked('Insufficient real samples/input events during continuous motion')
        return result

    def Temporal(self):
        selected = self.SelectForPick(self._args.raw_resource)
        offered = self.Modes()
        result = dict(selected=selected, series={})
        try:
            for mode in self._args.mode:
                if mode not in offered:
                    raise Blocked('Requested real 3D mode is not offered for this producer: ' + mode)
                self.Choose(kMode, mode)
                if mode == 'Volume':
                    self.Choose('FrameAnalysis.Preview.Volume.DensityGain', self._args.density_gain)
                for channel in self._args.channel:
                    self.Choose('FrameAnalysis.Preview.DisplayMode', channel)
                    for motion in ('drag', 'wheel'):
                        self.ClickName('FrameAnalysis.Preview.Volume.ResetOrbit')
                        self.LiveReady()
                        label = mode.lower().replace(' ', '-') + '-' + channel.lower() + '-' + motion
                        result['series'][label] = self.MotionSeries(motion, label)
            WriteJson(self._output / 'temporal-summary.json', result)
            bad = {label: series['summary'] for label, series in result['series'].items() if
                   series['summary']['publication_gaps'] or series['summary']['distinct_source_frames'] < 2 or
                   series['summary']['nonmonotonic_frames'] or series['summary']['geometry_changed']}
            if bad:
                raise AssertionError('Continuous publication had gaps, stopped advancing, regressed, or changed geometry: ' + repr(bad))
            return result
        finally:
            self.Choose('FrameAnalysis.Preview.DisplayMode', 'RGBA')
            if self.ControlText(kMode) == 'Volume':
                self.Choose('FrameAnalysis.Preview.Volume.DensityGain', '100x')
            self.ClickName('FrameAnalysis.Preview.Volume.ResetOrbit')


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--project', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--expected-pid', type=int, required=True)
    parser.add_argument('--expected-executable', type=Path)
    parser.add_argument('--widget', default=kWidget)
    parser.add_argument('--rpc-timeout', type=float, default=20)
    parser.add_argument('--stage', choices=('temporal',), default='temporal')
    parser.add_argument('--raw-resource', default='VolumetricLightCurrent')
    parser.add_argument('--graph-prefix', default='SceneCamera')
    parser.add_argument('--mode', action='append', choices=('Orbit slices', 'Volume'))
    parser.add_argument('--channel', action='append', choices=('RGBA', 'Alpha'))
    parser.add_argument('--density-gain', choices=('1x', '10x', '100x', '1000x'), default='100x')
    parser.add_argument('--duration', type=float, default=2.)
    parser.add_argument('--motion-period-ms', type=float, default=8.)
    parser.add_argument('--wheel-period-ms', type=float, default=120.)
    parser.add_argument('--sample-interval-ms', type=float, default=0.)
    parser.add_argument('--pixel-timeout', type=float, default=60.)
    parser.add_argument('--max-rows', type=int, default=8)
    args = parser.parse_args()
    args.mode, args.channel = args.mode or ['Orbit slices', 'Volume'], args.channel or ['RGBA', 'Alpha']
    args.use_selection, args.boundary, args.allow_partial, args.dock_size = False, 'either', False, None
    args.range, args.max_candidates, args.later_frames = 'Selected mip / slice', 1, 12
    args.small_size, args.camera_name = (1100, 760), 'M2 Preview Camera'
    if args.expected_pid <= 0 or not 1 <= args.max_rows <= 32 or not 1. <= args.duration <= 30.:
        parser.error('Use positive PID, max-rows 1..32 and duration 1..30 seconds')
    if not 1. <= args.motion_period_ms <= 1000. or not 1. <= args.wheel_period_ms <= 1000. or not 0. <= args.sample_interval_ms <= 1000.:
        parser.error('Input periods must be 1..1000ms and sample interval 0..1000ms')
    existed, driver = args.output.exists(), None
    try:
        driver = VolumeTemporalDriver(args)
        state = driver.Rpc('editor.observe', dict(max_entities=1, max_logs=4))
        if Path(state.get('project_path', '')).resolve() != driver._project:
            raise Blocked('Pinned Editor project differs from the selected private project')
        scale = driver.Rpc('editor.content_scale')
        driver._scale = float(scale['scale'])
        driver._report['content_scale'] = scale
        WriteJson(driver._output / 'initial-state.json', state)
        driver.Check('continuous native 3D publication and visible viewport evidence', driver.Temporal)
        return driver.Finish()
    except Exception as error:
        if driver:
            return driver.Finish(error)
        result = dict(status='BLOCKED' if isinstance(error, Blocked) else 'FAIL', error=repr(error), requested_stage=args.stage)
        if not existed and args.output.is_dir() and Inside(args.output, kArtifactRoot):
            WriteJson(args.output / 'result.json', result)
        print(result)
        return 3 if isinstance(error, Blocked) else 1


if __name__ == '__main__':
    raise SystemExit(Main())
