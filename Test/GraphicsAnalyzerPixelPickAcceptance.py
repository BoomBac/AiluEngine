"""Native frozen-frame pixel picking in one caller-owned private Editor; never launches, saves scenes, or kills processes.

Select real filtered resources, click the Live image to retain one full mip/slice, then inspect actual hover/click text and native images.
Coordinates are checked against an independent viewport/zoom/pan calculation. Exact numeric decoding belongs to the GPU known-pattern oracle.
"""
import argparse
import math
from pathlib import Path
import re
import time

from GraphicsAnalyzerPreviewLayoutAcceptance import PreviewLayoutDriver
from GraphicsAnalyzerAcceptance import Blocked, Inside, WriteJson, kArtifactRoot, kWidget


kIdentityKeys = ('revision', 'frame', 'view', 'execution', 'pass_record', 'boundary', 'access', 'resource', 'version', 'mip', 'slice')
kPixelPattern = re.compile(r'^(?P<mode>Locked|Hover) \((?P<display_x>\d+), (?P<display_y>\d+)\) = \((?P<values>[^)]*)\) '
                           r'\| (?P<format>\S+) (?P<kind>exact raw uint|exact raw sint|decoded linear/normalized) '
                           r'\| source \((?P<source_x>\d+), (?P<source_y>\d+)(?:, (?P<source_z>\d+))?\)'
                           r'(?P<thumbnail> \[thumbnail nearest sample\])? '
                           r'\| M(?P<mip>\d+) S(?P<slice>\d+) \| Capture (?P<revision>\d+) Frame (?P<frame>\d+) '
                           r'V(?P<view>[0-9a-fA-F]+) G(?P<execution>\d+) \| #(?P<pass_record>\d+) (?P<boundary>Before|After) '
                           r'access (?P<access>\d+) R(?P<resource>\d+) v(?P<version>\d+)$')


class PixelPickDriver(PreviewLayoutDriver):
    def PixelState(self):
        text = self.Text('FrameAnalysis.Preview.PixelPick')
        match = kPixelPattern.match(text)
        if not match:
            return None
        fields = match.groupdict()
        state = {name: fields[name] if name == 'boundary' else int(fields[name], 16 if name == 'view' else 10) for name in kIdentityKeys}
        state.update(locked=fields['mode'] == 'Locked', display=[int(fields['display_x']), int(fields['display_y'])],
                     source=[int(fields['source_x']), int(fields['source_y'])], resampled=bool(fields['thumbnail']),
                     format=fields['format'], kind=fields['kind'], values=fields['values'], text=text)
        if fields['source_z'] is not None:
            state['source'].append(int(fields['source_z']))
        if state['kind'] in ('exact raw uint', 'exact raw sint'):
            state['exact_integers'] = [int(value.strip()) for value in state['values'].split(',')]
        return state

    @staticmethod
    def PixelIdentity(state):
        return tuple(state[key] for key in kIdentityKeys)

    def SelectForPick(self, query):
        self.Prepare()
        self.UseLive()
        self.Search(query)
        rows = self.TableRows('FrameAnalysis.Resources.Table')
        if not rows:
            raise Blocked('No visible resource-table viewport')
        # The filtered row count is not exposed. Only the first native row is attempted; no empty-row fallback is used.
        self.Click(rows[0], 'select-first-real-filtered-pixel-resource')
        scope = self.Scope()
        if scope is None:
            raise Blocked('Filtered resource has no actual explicit access: ' + query)
        return dict(query=query, scope=scope, preview=self.Text('FrameAnalysis.Preview.Status'))

    def CaptureForPick(self, query):
        self.Prepare()
        self.Choose('GraphicsAnalyzer.Source', 'Captured frame')
        before_revision = self.CaptureRevision()
        selected = self.SelectForPick(query)
        initial = self.RootState()
        live_revision = self.CaptureRevision()
        has_range = any(element['name'] == 'GraphicsAnalyzer.CaptureRange' for element in self.Widget()['elements'])
        initial_range = self.ControlText('GraphicsAnalyzer.CaptureRange') if has_range else None
        self.Wait(lambda: self.Text('FrameAnalysis.Preview.Status').startswith('Live | Frame'),
                  'real Live image is ready for direct picking', self._args.pixel_timeout)
        self.ClickName('FrameAnalysis.Preview.Fit')
        image = self.Element('FrameAnalysis.Preview.Image')
        point = [image['rect'][0] + image['rect'][2] * .5, image['rect'][1] + image['rect'][3] * .5]
        self.MovePoint(point)
        sample = self.Wait(lambda: re.match(r'^Live display \((\d+), (\d+)\)', self.Text('FrameAnalysis.Preview.PixelPick')),
                           'actual Live source coordinates under the pointer')
        expected = [int(sample[1]), int(sample[2])]
        time.sleep(.6)
        if self.CaptureRevision() != live_revision or self.ControlText('GraphicsAnalyzer.Source') != 'Live':
            raise AssertionError('Live hover unexpectedly captured or froze a frame')
        self.ClickPoint(point, 'pick-live-image-without-extra-button')
        self.Wait(lambda: self.CaptureRevision() > before_revision and self.ControlText('GraphicsAnalyzer.Source') == 'Captured frame',
                  'new explicit pixel capture published and selected', self._args.pixel_timeout)
        ready = self.WaitPixels()
        if self.ScopeKey(ready['preview']) != self.ScopeKey(selected['scope']):
            raise AssertionError('Capture for pick selected a different View/pass/access/mip/slice')
        after = self.RootState()
        if (after['mode'], after['staged_accesses'], after['staged_images']) != (
                initial['mode'], initial['staged_accesses'], initial['staged_images']) or (
                has_range and self.ControlText('GraphicsAnalyzer.CaptureRange') != initial_range):
            raise AssertionError('Pixel capture changed the normal capture mode/range or staged queue')
        # No pointer movement follows the click until this read: the original clicked coordinates must publish their value and lock automatically.
        locked = self.Wait(lambda: self.PixelState() if self.PixelState() and self.PixelState()['locked'] else None,
                           'original Live click automatically locked retained pixel values', self._args.pixel_timeout)
        if locked['display'] != expected or self.PixelIdentity(locked) != self.PixelIdentity(ready['preview']):
            raise AssertionError('Next-frame publication lost the clicked source coordinates or image identity')
        self.ClickPoint(point, 'unlock-automatically-retained-click-before-hover-checks')
        self.Wait(lambda: self.PixelState() if self.PixelState() and not self.PixelState()['locked'] else None,
                  'same original pixel unlocks without another capture')
        return dict(selected=selected, before=initial, after=after, ready=ready, capture_controls_preserved=True,
                    direct_click=True, hover_did_not_capture=True, clicked_coordinates=expected, automatically_locked=locked)

    def ImageModel(self, preview, fit):
        rect = self.Element('FrameAnalysis.Preview.Image')['rect']
        zoom = max(.1, min(32., min(rect[2] / preview['width'], rect[3] / preview['height']))) if fit else 1.
        return dict(rect=rect, center=[rect[0] + rect[2] * .5, rect[1] + rect[3] * .5], zoom=zoom, pan=[0., 0.])

    def MovePoint(self, point):
        element = self.Element('FrameAnalysis.Preview.Image')
        hwnd, x, y, unused = self.Pointer([point[0] - .5, point[1] - .5, 1., 1.], element['host'])
        return dict(hwnd=hwnd, native_point=[x, y], logical_point=[x / self._scale, y / self._scale])

    def Probe(self, preview, model, label):
        # Aim at the center of the central source texel, then account for the actual native pointer quantization.
        target = [preview['width'] // 2, preview['height'] // 2]
        point = [model['center'][axis] + model['pan'][axis] + (target[axis] + .5 - preview[dimension] * .5) * model['zoom']
                 for axis, dimension in enumerate(('width', 'height'))]
        native = self.MovePoint(point)
        expected = [math.floor((native['logical_point'][axis] - model['center'][axis] - model['pan'][axis]) / model['zoom']
                               + preview[dimension] * .5) for axis, dimension in enumerate(('width', 'height'))]
        state = self.Wait(lambda: self.PixelState(), 'actual pixel hover text')
        if state['display'] != expected or state['source'] != expected or state['resampled']:
            raise AssertionError('Native hover mapped to the wrong frozen source pixel: ' + repr(dict(expected=expected, actual=state)))
        if self.PixelIdentity(state) != self.PixelIdentity(preview):
            raise AssertionError('Pixel pick identity differs from the frozen image')
        return dict(label=label, model=model.copy(), pointer=native, expected=expected, state=state)

    def ClickPoint(self, point, label):
        element = self.Element('FrameAnalysis.Preview.Image')
        self.Click(dict(name=label, rect=[point[0] - .5, point[1] - .5, 1., 1.], host=element['host']), label)

    def Navigation(self, preview):
        self.ClickName('FrameAnalysis.Preview.Fit')
        fit = self.Probe(preview, self.ImageModel(preview, True), 'fit')
        self.ClickName('FrameAnalysis.Preview.OneToOne')
        model = self.ImageModel(preview, False)
        one = self.Probe(preview, model, 'one-to-one')
        image = self.Element('FrameAnalysis.Preview.Image')
        anchor = [round(value * self._scale) / self._scale for value in model['center']]
        self.Wheel(dict(image, rect=[anchor[0] - .5, anchor[1] - .5, 1., 1.]), 120)
        old_zoom = model['zoom']
        model['zoom'] = min(32., old_zoom * 1.1)
        ratio = model['zoom'] / old_zoom
        model['pan'] = [anchor[axis] - model['center'][axis] - (anchor[axis] - model['center'][axis]) * ratio for axis in range(2)]
        zoomed = self.Probe(preview, model, 'wheel-zoom')
        start = model['center']
        end = [start[0] + 18., start[1] + 12.]
        self.Drag(start, end, image['host'], 'native-pixel-preview-pan')
        delta = [(round(end[axis] * self._scale) - round(start[axis] * self._scale)) / self._scale for axis in range(2)]
        model['pan'] = [model['pan'][axis] + delta[axis] for axis in range(2)]
        panned = self.Probe(preview, model, 'drag-pan')
        self.ClickName('FrameAnalysis.Preview.Fit')
        restored = self.Probe(preview, self.ImageModel(preview, True), 'fit-restored')
        return dict(fit=fit, one_to_one=one, zoomed=zoomed, panned=panned, restored=restored)

    def LockAndChannels(self, preview):
        model = self.ImageModel(preview, True)
        baseline = self.Probe(preview, model, 'lock-baseline')
        point = baseline['pointer']['logical_point']
        self.ClickPoint(point, 'lock-actual-source-pixel')
        locked = self.Wait(lambda: self.PixelState() if self.PixelState() and self.PixelState()['locked'] else None, 'pixel locked')
        self.MovePoint([point[0] + 8., point[1] + 5.])
        if self.PixelState() != locked:
            raise AssertionError('Hover changed a click-locked pixel')
        channels = {}
        for channel in ('Red', 'Green', 'Blue', 'Alpha', 'RGBA'):
            self.Choose('FrameAnalysis.Preview.DisplayMode', channel)
            self.WaitPixels()
            state = self.PixelState()
            if state != locked:
                raise AssertionError('Display channel changed the exact raw/decoded pixel value or identity')
            channels[channel] = state
        self.ClickName('FrameAnalysis.Preview.Fit')
        self._pixel_snapshot_serial = getattr(self, '_pixel_snapshot_serial', 0) + 1
        self.Snapshot('locked-pixel-' + str(preview['revision']) + '-' + str(self._pixel_snapshot_serial))
        # Channel changes Fit the image; return to the same source texel through the same independent Fit calculation.
        self.ClickPoint(point, 'unlock-same-source-pixel')
        self.Wait(lambda: self.PixelState() if self.PixelState() and not self.PixelState()['locked'] else None, 'same pixel unlocked')
        rect = model['rect']
        image_bounds = [model['center'][axis] - preview[dimension] * model['zoom'] * .5
                        for axis, dimension in enumerate(('width', 'height'))]
        candidates = ([rect[0] + 1., rect[1] + 1.], [rect[0] + rect[2] - 2., rect[1] + rect[3] - 2.])
        outside = next((candidate for candidate in candidates if not (
            image_bounds[0] <= candidate[0] < image_bounds[0] + preview['width'] * model['zoom'] and
            image_bounds[1] <= candidate[1] < image_bounds[1] + preview['height'] * model['zoom'])), None)
        if outside is None:
            fit_control = self.Element('FrameAnalysis.Preview.Fit')['rect']
            outside = [fit_control[0] + 4., fit_control[1] + 4.]
        self.MovePoint(outside)
        self.Wait(lambda: self.PixelState() is None, 'outside-image pointer has no fabricated pixel value')
        return dict(locked=locked, channels=channels, outside_pointer=outside, outside_text=self.Text('FrameAnalysis.Preview.PixelPick'))

    def ShakyClick(self, preview):
        self.ClickName('FrameAnalysis.Preview.OneToOne')
        model = self.ImageModel(preview, False)
        before = self.Probe(preview, model, 'before-small-click-motion')
        start = before['pointer']['logical_point']
        end = [start[0] + 2., start[1]]
        self.Drag(start, end, self.Element('FrameAnalysis.Preview.Image')['host'], 'native-two-pixel-click-motion')
        logical_end = [round(value * self._scale) / self._scale for value in end]
        expected = [math.floor(logical_end[axis] - model['center'][axis] + preview[dimension] * .5)
                    for axis, dimension in enumerate(('width', 'height'))]
        state = self.Wait(lambda: self.PixelState() if self.PixelState() and self.PixelState()['locked'] else None,
                          'two-pixel motion remains a click and locks its release texel')
        if state['display'] != expected or state['source'] != expected or self.PixelIdentity(state) != self.PixelIdentity(preview):
            raise AssertionError('A small click motion changed the image pan or selected the wrong release texel')
        self.ClickPoint(logical_end, 'unlock-small-motion-pixel')
        self.Wait(lambda: self.PixelState() if self.PixelState() and not self.PixelState()['locked'] else None, 'small-motion pixel unlocked')
        restored = self.Probe(preview, model, 'small-click-keeps-zero-pan')
        return dict(before=before, release=state, expected_release=expected, expected_pan=[0., 0.], restored=restored,
                    native_motion=[logical_end[axis] - start[axis] for axis in range(2)])

    def ThemeGeometryNames(self):
        return ('FrameAnalysis.Preview.Pane', 'FrameAnalysis.Preview.Image',
                'FrameAnalysis.Preview.PixelPick')

    def PixelThemes(self, preview):
        self.ClickName('FrameAnalysis.Preview.Fit')
        probe = self.Probe(preview, self.ImageModel(preview, True), 'theme-baseline')
        self.ClickPoint(probe['pointer']['logical_point'], 'lock-for-paired-theme-evidence')
        baseline = self.PixelState()
        if self._theme is None:
            self._theme = self.Rpc('editor.theme')
        geometry = None
        result = {}
        for preset in ('Light', 'Dark'):
            theme = self.Rpc('editor.theme', dict(preset=preset))
            if theme.get('preset') != preset:
                raise AssertionError('Requested actual theme did not apply')
            time.sleep(.4)
            current = {name: self.Element(name)['rect'] for name in self.ThemeGeometryNames()}
            if geometry is not None and current != geometry:
                raise AssertionError('Light/Dark changed pixel-picking control geometry')
            geometry = current
            if self.PixelState() != baseline:
                raise AssertionError('Theme switch changed the locked source value or identity')
            label = 'pixel-pick-' + str(preview['revision']) + '-' + preset.lower()
            result[preset] = dict(theme=theme, geometry=current, pick=self.PixelState(), screenshot=self.Snapshot(label))
        return dict(themes=result, visual_review='NOT_RUN; inspect paired actual presented PNGs')

    def Resource(self, query):
        capture = self.CaptureForPick(query)
        preview = capture['ready']['preview']
        navigation = self.Navigation(preview)
        shaky_click = self.ShakyClick(preview)
        self.ClickName('FrameAnalysis.Preview.Fit')
        channels = self.LockAndChannels(preview)
        themes = self.PixelThemes(preview)
        if 'SurfacePrimitiveIdentity' in query and channels['locked']['kind'] != 'exact raw uint':
            raise AssertionError('Surface primitive identity did not expose exact unsigned integer components')
        return dict(query=query, capture=capture, navigation=navigation, shaky_click=shaky_click, lock_channels=channels, themes=themes,
                    numeric_oracle='Separate known-pattern native GPU suite; no invented scene pixel values')


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--project', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--expected-pid', type=int, required=True)
    parser.add_argument('--expected-executable', type=Path)
    parser.add_argument('--widget', default=kWidget)
    parser.add_argument('--rpc-timeout', type=float, default=20)
    parser.add_argument('--stage', choices=('all',), default='all')
    parser.add_argument('--resource', action='append', help='Real renderer resource search, e.g. ToneMappedColor or _SurfacePrimitiveIdentity')
    parser.add_argument('--graph-prefix', default='SceneCamera')
    parser.add_argument('--max-rows', type=int, default=8)
    parser.add_argument('--pixel-timeout', type=float, default=40)
    args = parser.parse_args()
    args.resource = args.resource or ['ToneMappedColor', '_SurfacePrimitiveIdentity']
    args.use_selection, args.boundary, args.allow_partial, args.dock_size = False, 'either', False, None
    args.range, args.max_candidates, args.later_frames = 'Selected mip / slice', 1, 12
    args.small_size, args.camera_name = (1100, 760), 'M2 Preview Camera'
    if args.expected_pid <= 0 or not 1 <= args.max_rows <= 32:
        parser.error('Use positive PID and max-rows 1..32')
    existed, driver = args.output.exists(), None
    try:
        driver = PixelPickDriver(args)
        state = driver.Rpc('editor.observe', dict(max_entities=1, max_logs=4))
        if Path(state.get('project_path', '')).resolve() != driver._project:
            raise Blocked('Pinned Editor project differs from the selected private project')
        scale = driver.Rpc('editor.content_scale')
        driver._scale = float(scale['scale'])
        driver._report['content_scale'] = scale
        WriteJson(driver._output / 'initial-state.json', state)
        for query in args.resource:
            driver.Check('native pixel pick ' + query, lambda query=query: driver.Resource(query))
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
