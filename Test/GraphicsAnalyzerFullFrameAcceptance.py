"""Native single-frame, per-pass texture capture and button-free picking in one caller-owned private Editor.

The caller holds the machine Desktop/GPU lease and owns Editor lifecycle. This driver never launches or kills a process.
Capture is requested before resource selection and without staging; several retained resources must share that one frame identity.
Each image belongs to a pass input/output boundary within that frame; this does not request multi-frame or per-draw history.
Known-pattern numerical coverage and capture completeness belong to the separate native GPU fixture, not scene color assumptions.
"""
import argparse
from pathlib import Path
import re

from GraphicsAnalyzerPixelPickAcceptance import PixelPickDriver
from GraphicsAnalyzerAcceptance import Blocked, Inside, WriteJson, kArtifactRoot, kWidget


kFullFrameMode = 'Full frame (per pass)'
kCapturedSource = 'Captured frame'
kRemovedPickButton = 'FrameAnalysis.Preview.CaptureForPick'


class FullFrameDriver(PixelPickDriver):
    def Prepare(self):
        self.EnsureOpen()
        self.Choose('GraphicsAnalyzer.Content', 'Resources')
        for name in ('GraphicsAnalyzer.CaptureMode', 'GraphicsAnalyzer.CaptureBudget', 'GraphicsAnalyzer.CancelCapture'):
            self.Element(name)
        self.AssertNoPickButton()
        return self.RootState()

    def AssertNoPickButton(self):
        if any(element['name'] == kRemovedPickButton for element in self.Widget()['elements']):
            raise AssertionError('The extra Capture for pick button is still present')

    def CaptureFrame(self):
        self.EnsureOpen()
        previous = self.CaptureRevision()
        self.ClickName('GraphicsAnalyzer.Capture')
        self.Wait(lambda: self.CaptureRevision() > previous and self.Text('GraphicsAnalyzer.Status').startswith('Ready'),
                  'new Ready captured frame revision', self._args.pixel_timeout)
        status = self.Text('GraphicsAnalyzer.Status')
        if self.ControlText('GraphicsAnalyzer.Source') != kCapturedSource:
            raise AssertionError('Capture did not select the captured-frame source')
        return dict(previous_revision=previous, revision=self.CaptureRevision(), observed_status=status)

    def SelectCapturedResource(self, query, revision):
        if self.ControlText('GraphicsAnalyzer.Source') != kCapturedSource or self.CaptureRevision() != revision:
            raise AssertionError('Retained resource browsing left the original captured frame')
        self.Search(query)
        rows = self.TableRows('FrameAnalysis.Resources.Table')
        if not rows:
            raise Blocked('No resource-table viewport for query ' + query)
        self.Click(rows[0], 'select-unstaged-resource-from-full-frame-' + query)
        scope = self.Scope()
        if scope is None:
            raise Blocked('Filtered retained resource has no explicit access: ' + query)
        ready = self.WaitPixels()
        if ready['preview']['revision'] != revision or self.CaptureRevision() != revision:
            raise AssertionError('Selecting a retained resource silently requested another capture')
        self.AssertNoPickButton()
        return dict(query=query, scope=scope, ready=ready)

    def ThemeGeometryNames(self):
        return ('FrameAnalysis.Preview.Pane', 'FrameAnalysis.Preview.Image', 'FrameAnalysis.Preview.PixelPick',
                'GraphicsAnalyzer.Capture', 'GraphicsAnalyzer.CaptureMode', 'GraphicsAnalyzer.CaptureBudget')

    def SelectCapturedGraph(self):
        items = self.Options('GraphicsAnalyzer.Graph')
        self._report['captured_graph_options'] = [item['text'] for item in items]
        labels = [item['text'] for item in items if item['text'].startswith(self._args.graph_prefix)]
        self.ClosePopup(items[0]['host'])
        if len(labels) != 1:
            raise Blocked('Use --graph-prefix matching one actual captured graph: ' + repr(labels))
        self.Choose('GraphicsAnalyzer.Graph', labels[0])
        return labels[0]

    def PreviewPayload(self):
        match = re.search(r'\| Preview payload ([\d.]+)/([\d.]+) MiB', self.Text('FrameAnalysis.Preview.Status'))
        if match is None:
            raise AssertionError('Ready retained preview has no payload/budget observation')
        return dict(used_mib=float(match[1]), budget_mib=float(match[2]))

    def ArrayCache(self, query, revision):
        initial = self.PreviewPayload()
        selected = self.SelectCapturedResource(query, revision)
        items = self.Options('FrameAnalysis.Preview.Slice')
        labels = [item['text'] for item in items]
        self.ClosePopup(items[0]['host'])
        if len(labels) < 4:
            raise Blocked('Cache rollover requires a real array with at least four captured layers: ' + query)
        seen, cumulative_bytes, resets, previous = set(), initial['used_mib'] * 1024 * 1024, 0, initial
        results = []
        for label in labels:
            self.Choose('FrameAnalysis.Preview.Slice', label)
            preview = self.WaitPixels()['preview']
            payload = self.PreviewPayload()
            key = self.PixelIdentity(preview)
            if key not in seen:
                seen.add(key)
                cumulative_bytes += preview['width'] * preview['height'] * 16
            if payload['used_mib'] < previous['used_mib']:
                resets += 1
            if payload['used_mib'] > payload['budget_mib'] + .05:
                raise AssertionError('On-demand GPU display payload exceeded its reported budget')
            if preview['revision'] != revision or self.CaptureRevision() != revision:
                raise AssertionError('Array layer browsing requested a new frame capture')
            self.ClickName('FrameAnalysis.Preview.Fit')
            probe = self.Probe(preview, self.ImageModel(preview, True), 'captured-array-' + label)
            results.append(dict(layer=label, preview=preview, payload=payload, probe=probe))
            previous = payload
            if cumulative_bytes > initial['budget_mib'] * 1024 * 1024 and resets:
                break
        if cumulative_bytes <= initial['budget_mib'] * 1024 * 1024 or resets == 0:
            raise Blocked('Actual visited array payload did not demonstrate GPU cache rollover within this fixture')
        self.Choose('FrameAnalysis.Preview.Slice', labels[0])
        revisited = self.WaitPixels()['preview']
        if self.PixelIdentity(revisited) != self.PixelIdentity(results[0]['preview']):
            raise AssertionError('Revisiting an evicted display changed the immutable source identity')
        return dict(resource=query, selected=selected, initial_payload=initial, layers=results, cumulative_display_bytes=cumulative_bytes,
                    cache_resets=resets, revisited=revisited, revision=revision, screenshot=self.Snapshot('full-frame-array-cache-rollover'))

    def DefaultFullFrame(self):
        initial = self.Prepare()
        if initial['mode'] != kFullFrameMode:
            raise AssertionError('A newly opened Analyzer does not default to the full-frame mode: ' + initial['mode'])
        if self.ControlText('GraphicsAnalyzer.CaptureBudget') != '2 GiB':
            raise AssertionError('A newly opened Analyzer does not expose the expected default 2 GiB capture budget')
        # No StageTexture or ClearStaged action is performed. This is the main Capture button's first capture in this run.
        capture = self.CaptureFrame()
        revision = capture['revision']
        images = self.Wait(lambda: self.RootState()['images'] if self.RootState()['images'] and
                           self.RootState()['images']['pending'] == 0 else None,
                           'full-frame image results retired', self._args.pixel_timeout)
        if images['ready'] == 0:
            raise AssertionError('Full-frame capture retained no ready images')
        graph = self.SelectCapturedGraph()
        results = []
        frame = None
        for query in self._args.resource:
            selected = self.SelectCapturedResource(query, revision)
            preview = selected['ready']['preview']
            if frame is not None and preview['frame'] != frame:
                raise AssertionError('Resources selected after one full capture came from different frames')
            frame = preview['frame']
            navigation = self.Navigation(preview)
            self.ClickName('FrameAnalysis.Preview.Fit')
            channels = self.LockAndChannels(preview)
            if 'SurfacePrimitiveIdentity' in query and channels['locked']['kind'] != 'exact raw uint':
                raise AssertionError('Integer resource does not retain exact raw unsigned pixel values')
            if self.CaptureRevision() != revision:
                raise AssertionError('Pixel hover/navigation/locking changed the captured revision')
            results.append(dict(selected=selected, navigation=navigation, lock_channels=channels,
                                screenshot=self.Snapshot('full-frame-resource-' + str(len(results)))))
        themes = self.PixelThemes(results[-1]['selected']['ready']['preview'])
        cache = self.ArrayCache(self._args.cache_resource, revision) if self._args.cache_resource else None
        return dict(initial=initial, capture=capture, graph=graph, final=self.RootState(), resources=results, themes=themes,
                    array_cache=cache, capture_requests=1, staging_actions=0, numeric_oracle='Separate known-pattern GPU fixture')

    def LiveClick(self):
        self.AssertNoPickButton()
        capture = self.CaptureForPick(self._args.resource[0])
        preview = capture['ready']['preview']
        probe = self.Probe(preview, self.ImageModel(preview, True), 'live-click-retained-pixels')
        return dict(capture=capture, probe=probe, screenshot=self.Snapshot('live-direct-click'))

    def MetadataAlternative(self):
        self.Prepare()
        self.Choose('GraphicsAnalyzer.CaptureMode', 'Metadata only')
        capture = self.CaptureFrame()
        root = self.RootState()
        if root['images'] is not None:
            raise AssertionError('Metadata-only alternative unexpectedly retained image slots')
        result = dict(capture=capture, root=root, screenshot=self.Snapshot('metadata-only-alternative'))
        self.Choose('GraphicsAnalyzer.CaptureMode', kFullFrameMode)
        return result


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--project', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--expected-pid', type=int, required=True)
    parser.add_argument('--expected-executable', type=Path)
    parser.add_argument('--widget', default=kWidget)
    parser.add_argument('--rpc-timeout', type=float, default=20)
    parser.add_argument('--stage', choices=('all', 'capture', 'live', 'metadata'), default='all')
    parser.add_argument('--resource', action='append')
    parser.add_argument('--cache-resource', help='Optional real array resource, e.g. _CameraDirectionalShadowMap, to demonstrate display-cache rollover')
    parser.add_argument('--graph-prefix', default='SceneCamera')
    parser.add_argument('--max-rows', type=int, default=8)
    parser.add_argument('--pixel-timeout', type=float, default=120)
    args = parser.parse_args()
    args.resource = args.resource or ['ToneMappedColor', '_SurfacePrimitiveIdentity']
    args.use_selection, args.boundary, args.allow_partial, args.dock_size = False, 'either', True, None
    args.range, args.max_candidates, args.later_frames = 'Selected mip / slice', 1, 12
    args.small_size, args.camera_name = (1100, 760), 'M2 Preview Camera'
    if args.expected_pid <= 0 or not 1 <= args.max_rows <= 32:
        parser.error('Use positive PID and max-rows 1..32')
    existed, driver = args.output.exists(), None
    try:
        driver = FullFrameDriver(args)
        state = driver.Rpc('editor.observe', dict(max_entities=1, max_logs=4))
        if Path(state.get('project_path', '')).resolve() != driver._project:
            raise Blocked('Pinned Editor project differs from selected private project')
        scale = driver.Rpc('editor.content_scale')
        driver._scale = float(scale['scale'])
        driver._report['content_scale'] = scale
        WriteJson(driver._output / 'initial-state.json', state)
        if args.stage in ('all', 'capture'):
            driver.Check('default full-frame capture and unstaged resource picking', driver.DefaultFullFrame)
        if args.stage in ('all', 'live'):
            driver.Check('Live direct image click captures next frame', driver.LiveClick)
        if args.stage in ('all', 'metadata'):
            driver.Check('metadata-only capture remains available', driver.MetadataAlternative)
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
