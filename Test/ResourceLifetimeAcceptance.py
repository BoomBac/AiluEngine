"""Native Resource Lifetime checks against one caller-owned private Editor session.

Uses the existing guarded Windows input and capture transport. It never starts, discovers or kills an Editor.
Pass/resource click coordinates, when supplied, must be taken from the current native timeline geometry.
CPU compiler/peak tests are independent; captures require human/model visual review before visual acceptance.
"""
import argparse
import ctypes
from ctypes import wintypes
import hashlib
import json
from pathlib import Path
import re
import sys
import time

sys.dont_write_bytecode = True

from GraphicsAnalyzerAcceptance import Blocked, Contains, Inside, WriteJson, kArtifactRoot, kWidget
from GraphicsAnalyzerFixture import FixtureClient
from RenderGraphCanvasAcceptance import CanvasDriver


kPrefix = 'ResourceLifetime.'


class LifetimeDriver(CanvasDriver):
    def Prepare(self):
        self.EnsureOpen()
        if self._args.source == 'captured':
            self.Choose('GraphicsAnalyzer.CaptureMode', 'Metadata only')
            self.Choose('GraphicsAnalyzer.Source', 'Captured frame')
            if self._args.capture or self.CaptureRevision() == 0:
                self.CaptureFrame()
        else:
            self.Choose('GraphicsAnalyzer.Source', 'Live')
        self.Choose('GraphicsAnalyzer.Content', 'Resource Lifetime')
        if self.ControlText('GraphicsAnalyzer.Graph') == 'All frame events':
            items = self.Options('GraphicsAnalyzer.Graph')
            labels = [item['text'] for item in items if item['text'] != 'All frame events']
            self.ClosePopup(items[0]['host'])
            if not labels:
                raise Blocked('Current source contains no graph executions')
            self.Choose('GraphicsAnalyzer.Graph', labels[0])
        self.Wait(lambda: self.ReadState() if self.ReadState()['total'] > 0 else None, 'actual lifetime resource rows', 20)
        state = self.ReadState()
        if state['visible'] == 0:
            raise AssertionError('Default Resource Lifetime filters hid every real resource: search=' +
                                 repr(self.Element(kPrefix + 'Search').get('input_text')) + ', type=' +
                                 self.ControlText(kPrefix + 'Type') + ', group=' + self.ControlText(kPrefix + 'Group'))
        return state

    def Snapshot(self, label):
        result = super().Snapshot(label)
        try:
            from PIL import Image, ImageChops
        except ImportError as error:
            raise Blocked('Native image sanity requires existing Pillow; this driver does not install dependencies') from error
        path = self._output / (label + '.presented.png')
        with Image.open(path) as captured:
            image = captured.convert('RGB')
            timeline = self.Element(kPrefix + 'Timeline')['rect']
            x, y, width, height = timeline
            box = tuple(round(value * self._scale) for value in (x + 2, y + 2, x + width - 2, y + height - 2))
            if box[0] < 0 or box[1] < 0 or box[2] > image.width or box[3] > image.height or box[2] <= box[0] or box[3] <= box[1]:
                raise Blocked('Observed timeline crop lies outside the actual presented native client')
            sanity = {}
            for name, region in (('client', image), ('timeline', image.crop(box))):
                extrema = region.getextrema()
                maximum = ImageChops.lighter(ImageChops.lighter(region.getchannel('R'), region.getchannel('G')), region.getchannel('B'))
                histogram = maximum.histogram()
                black_pixels = sum(histogram[:2])
                pixel_count = region.width * region.height
                sanity[name] = dict(size=list(region.size), channel_extrema=[list(channel) for channel in extrema],
                                    black_fraction=black_pixels / pixel_count, nonblack_pixels=pixel_count - black_pixels,
                                    uniform=all(minimum == maximum for minimum, maximum in extrema))
            sanity.update(path=str(path), timeline_pixel_box=list(box), visual_review='NOT_RUN; numerical nonblank sanity only')
        self._report.setdefault('image_sanity', {})[label] = sanity
        WriteJson(self._output / (label + '.image-sanity.json'), sanity)
        result['image_sanity'] = sanity
        if any(sanity[region]['uniform'] or sanity[region]['nonblack_pixels'] == 0 for region in ('client', 'timeline')):
            raise AssertionError('Native client/timeline is uniform or entirely black; transport and chrome cannot establish visible rendering: ' + str(path))
        return result

    def ReadState(self):
        status = self.Text(kPrefix + 'Status')
        match = re.search(r'Rows (\d+)/(\d+).*?Cell ([\d.]+).*?Scroll ([\d.]+),([\d.]+)', status)
        if match is None:
            raise Blocked('Lifetime observable status has no valid row/view state: ' + status)
        return dict(text=status, visible=int(match[1]), total=int(match[2]), cell=float(match[3]),
                    scroll=[float(match[4]), float(match[5])], metrics=self.Text(kPrefix + 'Metrics'),
                    inspector=self.Text(kPrefix + 'Inspector'), selection=self.Text('GraphicsAnalyzer.Selection'),
                    graph=self.ControlText('GraphicsAnalyzer.Graph'), timeline=self.Element(kPrefix + 'Timeline')['rect'])

    def ClickTimeline(self, point, label):
        timeline = self.Element(kPrefix + 'Timeline')
        if not Contains(timeline['rect'], point):
            raise Blocked('Requested point is outside the observed Lifetime timeline')
        self.Click(dict(name=label, host=timeline['host'], rect=[point[0] - .5, point[1] - .5, 1, 1]), label)

    def Navigation(self):
        before = self.Prepare()
        self.ClickName(kPrefix + 'Fit')
        fitted = self.ReadState()
        self.ClickName(kPrefix + 'ZoomIn')
        zoomed = self.ReadState()
        if zoomed['cell'] <= fitted['cell']:
            raise AssertionError('Zoom in did not increase the observed pass cell width')
        self.ClickName(kPrefix + 'ZoomOut')
        zoomed_out = self.ReadState()
        if zoomed_out['cell'] >= zoomed['cell']:
            raise AssertionError('Zoom out did not decrease the observed pass cell width')
        # Enlarge enough to make horizontal navigation meaningful even on a short real graph.
        for unused in range(6):
            self.ClickName(kPrefix + 'ZoomIn')
        timeline = self.Element(kPrefix + 'Timeline')
        x, y, width, height = timeline['rect']
        start = [x + width * .75, y + height * .6]
        end = [x + width * .55, y + height * .5]
        before_pan = self.ReadState()
        self.MiddleDrag(start, end, timeline['host'])
        panned = self.ReadState()
        if panned['scroll'] == before_pan['scroll']:
            raise AssertionError('Middle-button pan did not change the observed timeline scroll')
        self.Snapshot('navigation-panned')
        self.ClickName(kPrefix + 'Fit')
        restored = self.ReadState()
        if restored['cell'] != fitted['cell'] or restored['scroll'][0] != 0:
            raise AssertionError('Fit did not restore the fitted pass width and horizontal origin')
        return dict(before=before, fitted=fitted, zoomed=zoomed, zoomed_out=zoomed_out, panned=panned, restored=restored)

    def Filters(self):
        before = self.Prepare()
        evidence = dict(before=before)
        try:
            self.InputText(kPrefix + 'Search', 'ResourceLifetime_no_matching_resource_604189')
            filtered = self.ReadState()
            if filtered['visible'] != 0 or filtered['total'] != before['total']:
                raise AssertionError('Nonmatching query changed snapshot identity/counts or retained visible rows')
            if filtered['metrics'] != before['metrics']:
                raise AssertionError('Search changed full-graph logical memory metrics')
            evidence['no_match'] = filtered
            self.Snapshot('filter-no-match')
            self.InputText(kPrefix + 'Search', '')
            for name, options in (('Type', ('Textures', 'Buffers', 'All types')),
                                  ('Group', ('Transient', 'Imported', 'Exported', 'All groups')),
                                  ('Sort', ('Size', 'Lifetime', 'First use'))):
                evidence[name.lower()] = []
                for option in options:
                    self.Choose(kPrefix + name, option)
                    state = self.ReadState()
                    if state['total'] != before['total'] or state['metrics'] != before['metrics']:
                        raise AssertionError('Display filter/sort changed full-graph statistics: ' + name)
                    evidence[name.lower()].append(dict(option=option, state=state))
            self.ClickName(kPrefix + 'LiveAtPass')
            evidence['live_at_pass'] = self.ReadState()
            self.Snapshot('live-at-pass')
            self.ClickName(kPrefix + 'LiveAtPass')
            evidence['restored'] = self.ReadState()
        finally:
            self.InputText(kPrefix + 'Search', '')
            self.Choose(kPrefix + 'Type', 'All types')
            self.Choose(kPrefix + 'Group', 'All groups')
            self.Choose(kPrefix + 'Sort', 'First use')
        return evidence

    def Selection(self):
        before = self.Prepare()
        if self._args.pass_point:
            self.ClickTimeline(self._args.pass_point, 'select-observed-compiled-pass')
            state = self.ReadState()
            if not re.search(r'^Pass \d+ \|', state['selection']):
                raise AssertionError('Timeline header click did not select a real pass')
        if not self._args.resource_point:
            raise Blocked('Selection requires --resource-point from a fresh native timeline capture')
        self.ClickTimeline(self._args.resource_point, 'select-observed-resource-lifetime')
        selected = self.ReadState()
        if not re.search(r'\| R\d+ v\d+ \|', selected['selection']):
            raise AssertionError('Timeline resource click did not select a versioned graph resource')
        if not selected['inspector'].strip() or 'Select a resource' in selected['inspector']:
            raise AssertionError('Resource click did not populate the real Inspector')
        if 'unknown' not in selected['inspector'].lower() and 'unavailable' not in selected['inspector'].lower():
            raise AssertionError('Inspector does not identify unmeasured allocation/alignment data')
        accesses = self.TableRows(kPrefix + 'Accesses')
        if not accesses:
            raise Blocked('Inspector has no visible access row viewport')
        self.Click(accesses[0], 'select-resource-actual-declared-access')
        access = self.ReadState()
        if not re.search(r'^Pass \d+ \|.*\| R\d+ v\d+ \| (?:Before|After) access \d+', access['selection']):
            raise AssertionError('Inspector access did not route exact pass/version/boundary/index')
        self.Snapshot('resource-access-selected')
        shared_selection = access['selection']
        shared = {}
        for content in ('Resources', 'Graph', 'Resource Lifetime'):
            self.Choose('GraphicsAnalyzer.Content', content)
            observed = self.Text('GraphicsAnalyzer.Selection')
            if observed != shared_selection:
                raise AssertionError('Content switch discarded the shared selection: ' + content)
            shared[content] = observed
        return dict(before=before, selected=selected, access=access, shared_selection=shared)

    def LifetimeThemes(self):
        self.Prepare()
        self._theme = self.Rpc('editor.theme')
        geometry = self.Element(kPrefix + 'Timeline')['rect']
        evidence = {}
        for index, preset in enumerate(('Light', 'Dark', 'Light')):
            applied = self.Rpc('editor.theme', dict(preset=preset))
            if applied.get('preset') != preset:
                raise AssertionError('Requested native theme pair was not applied')
            time.sleep(.4)
            state = self.ReadState()
            if state['timeline'] != geometry:
                raise AssertionError('Timeline geometry changed between Light and Dark')
            label = 'theme-' + preset.lower() + '-' + str(index)
            evidence[label] = dict(applied=applied, state=state)
            self.Snapshot(label)
        return dict(presets=evidence, visual_review='NOT_RUN; inspect actual paired native captures')

    def LiveIdentity(self):
        status = self.Text('GraphicsAnalyzer.Status')
        match = re.search(r'\| Live \| Frame (\d+) \| V([0-9a-fA-F]+) G(\d+)', status)
        return dict(frame=int(match[1]), view=int(match[2], 16), execution=int(match[3]), status=status) if match else None

    def LaterLive(self, previous, resource_name=None):
        def Observe():
            identity = self.LiveIdentity()
            if not identity or identity['frame'] <= previous['frame'] or identity['execution'] == previous['execution']:
                return None
            state = self.ReadState()
            if state['visible'] == 0 or state['total'] == 0:
                return None
            if resource_name is not None and state['inspector'].splitlines()[0] != resource_name:
                raise AssertionError('Continuous Live frames discarded or rebound the selected resource role: ' + state['inspector'])
            return dict(identity=identity, state=state)

        return self.Wait(Observe, 'fresh Live frame/execution and resource rows', 20)

    def LiveLifetime(self):
        if self._args.source != 'live':
            raise Blocked('The live phase requires --source live')
        original_uri = 'project://Scenes/M2Subresources.almap'
        alternate_uri = 'project://Scenes/Main.almap'
        initial_scene = self.Rpc('editor.observe', dict(max_entities=1, max_logs=0))['scene']
        if initial_scene.get('name') != 'M2Subresources':
            raise Blocked('Live scene cycling starts only in the caller-owned M2Subresources fixture')
        scene_paths = {uri: (self._project / 'Assets' / uri.removeprefix('project://')).resolve() for uri in (original_uri, alternate_uri)}
        if any(not Inside(path, self._project / 'Assets') or not path.is_file() for path in scene_paths.values()):
            raise Blocked('Both Live cycle scenes must exist inside the private project Assets directory')
        scene_hashes = {uri: hashlib.sha256(path.read_bytes()).hexdigest() for uri, path in scene_paths.items()}
        before = self.Prepare()
        self.ClickName(kPrefix + 'Fit')
        timeline = self.Element(kPrefix + 'Timeline')
        self.Wheel(timeline, 120 * 30)
        if self.ReadState()['scroll'][1] != 0:
            raise AssertionError('Native wheel did not return to the observed first resource row')
        x, y, unused_width, unused_height = timeline['rect']
        # Existing M2 fixture / real timeline contract: first native row was visually verified as _GBuffer0.
        self.ClickTimeline([x + 20, y + 122 + 14], 'select-first-observed-live-resource-label')
        selected = self.ReadState()
        resource_name = selected['inspector'].splitlines()[0]
        if resource_name != '_GBuffer0' or not re.search(r'\| R\d+ v\d+ \|', selected['selection']):
            raise AssertionError('Known first Live fixture row did not select its real _GBuffer0 resource: ' + selected['inspector'])
        identity = self.Wait(self.LiveIdentity, 'current Live frame/execution identity')
        frames = []
        for unused in range(3):
            later = self.LaterLive(identity, resource_name)
            frames.append(later)
            identity = later['identity']
        timeline = self.Element(kPrefix + 'Timeline')
        x, y, width, unused_height = timeline['rect']
        cell = self.ReadState()['cell']
        self.ClickTimeline([x + min(230, width * .45) + cell * .5, y + 12], 'select-observed-live-compiled-pass-zero')
        all_rows = self.ReadState()
        if not re.search(r'\| Pass 0 \|', all_rows['text']) or not re.search(r'^Pass \d+ \|', all_rows['selection']):
            raise AssertionError('Native Live header did not select compiled pass zero')
        live_toggled = False
        try:
            self.ClickName(kPrefix + 'LiveAtPass')
            live_toggled = True
            filtered = self.ReadState()
            if filtered['visible'] > all_rows['visible'] or filtered['total'] != all_rows['total']:
                raise AssertionError('Live-at-pass filter changed total resources or increased visible resources')
            if filtered['metrics'] != all_rows['metrics']:
                raise AssertionError('Live-at-pass filtering changed the full-graph logical memory statistics')
            self.Snapshot('live-at-current-pass')
        finally:
            if live_toggled:
                self.ClickName(kPrefix + 'LiveAtPass')
        scene_output = self._output / 'scene-cycle-rpc'
        scene_output.mkdir()
        scene_client = FixtureClient(self._project, self._pid, scene_output)
        cycle = []
        mutation_attempted = False
        restored = None
        try:
            for uri, expected_name in ((alternate_uri, 'Main'), (original_uri, 'M2Subresources')):
                self.Guard()
                previous = self.Wait(self.LiveIdentity, 'Live identity before private scene switch')
                mutation_attempted = True
                opened = scene_client.Rpc('scene.open', dict(scene_path=uri))
                if opened.get('scene_name') != expected_name:
                    raise AssertionError('scene.open did not return the requested private scene identity')
                observed = self.Wait(lambda: self.Rpc('editor.observe', dict(max_entities=1, max_logs=0))['scene'], 'active scene observation')
                if observed.get('name') != expected_name:
                    raise AssertionError('Observed scene name differs from the requested private scene')
                fresh = self.LaterLive(previous)
                # Observe another execution so an old per-view snapshot cannot satisfy scene-cycle readiness.
                fresh = self.LaterLive(fresh['identity'])
                if re.search(r'\| R\d+ v\d+ \|', fresh['state']['selection']):
                    raise AssertionError('Scene identity change retained a previous scene resource selection')
                cycle.append(dict(uri=uri, opened=opened, observed=observed, fresh=fresh))
                self.Snapshot('live-scene-' + expected_name.lower())
        finally:
            if mutation_attempted:
                self.Guard()
                current = self.Rpc('editor.observe', dict(max_entities=1, max_logs=0))['scene']
                if current.get('name') != initial_scene['name']:
                    scene_client.Rpc('scene.open', dict(scene_path=original_uri))
                restored = self.Rpc('editor.observe', dict(max_entities=1, max_logs=0))['scene']
                if restored.get('name') != initial_scene['name'] or restored.get('guid') != initial_scene.get('guid'):
                    raise AssertionError('Original private scene identity was not restored')
            current_hashes = {uri: hashlib.sha256(path.read_bytes()).hexdigest() for uri, path in scene_paths.items()}
            WriteJson(self._output / 'scene-cycle-restoration.json', dict(original=initial_scene, restored=restored,
                      scene_hashes_before=scene_hashes, scene_hashes_after=current_hashes, scene_files_unchanged=current_hashes == scene_hashes))
            if current_hashes != scene_hashes:
                raise AssertionError('Native Live scene cycling modified a scene asset; the driver never requests scene saves')
        return dict(before=before, selected=selected, consecutive_observations=frames, live_at_pass=dict(all_rows=all_rows, filtered=filtered),
                    scene_cycle=cycle, restored=restored, scene_files_unchanged=True,
                    limitation='Observes native immutable snapshot navigation across frames/scenes; does not instrument raw-pointer access')


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--project', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--expected-pid', type=int, required=True)
    parser.add_argument('--expected-executable', type=Path)
    parser.add_argument('--widget', default=kWidget)
    parser.add_argument('--rpc-timeout', type=float, default=20)
    parser.add_argument('--stage', choices=('probe', 'navigation', 'filters', 'selection', 'themes', 'live'), default='probe')
    parser.add_argument('--source', choices=('captured', 'live'), default='captured')
    parser.add_argument('--capture', action='store_true', help='Capture a fresh metadata frame before this phase')
    parser.add_argument('--max-rows', type=int, default=8)
    parser.add_argument('--resource-point', type=float, nargs=2, metavar=('X', 'Y'))
    parser.add_argument('--pass-point', type=float, nargs=2, metavar=('X', 'Y'))
    parser.add_argument('--host-size', type=int, nargs=2, metavar=('WIDTH', 'HEIGHT'), help='Resize only the pinned native host; restored by Finish')
    args = parser.parse_args()
    args.small_size, args.camera_name, args.use_selection = (1100, 760), 'M2 Preview Camera', False
    if args.expected_pid <= 0 or not 1 <= args.max_rows <= 32:
        parser.error('Use positive expected PID and max-rows 1..32')
    if args.host_size and (min(args.host_size) < 400 or max(args.host_size) > 8192):
        parser.error('Use native host dimensions between 400 and 8192')
    output_existed, driver = args.output.exists(), None
    try:
        driver = LifetimeDriver(args)
        state = driver.Rpc('editor.observe', dict(max_entities=1, max_logs=4))
        if Path(state.get('project_path', '')).resolve() != driver._project:
            raise Blocked('Editor project does not match the selected private session')
        scale = driver.Rpc('editor.content_scale')
        driver._scale = float(scale['scale'])
        driver._report['content_scale'] = scale
        WriteJson(driver._output / 'initial-state.json', state)
        if args.host_size:
            driver.Chrome('before-host-resize')
            driver.Guard()
            hwnd = driver._hwnd
            if driver.WindowPid(hwnd) != driver._pid:
                raise Blocked('Native host changed ownership before resizing')
            rectangle = wintypes.RECT()
            if not driver._user.GetWindowRect(hwnd, ctypes.byref(rectangle)):
                raise Blocked('Cannot read the pinned native host rectangle')
            driver._resized[hwnd] = (rectangle.left, rectangle.top, rectangle.right - rectangle.left, rectangle.bottom - rectangle.top)
            if not driver._user.SetWindowPos(hwnd, None, 0, 0, *args.host_size, 0x0014):
                raise Blocked('Cannot resize the pinned native host for full-window screenshots')
            time.sleep(.5)
            driver._report['host_size'] = list(args.host_size)
        phases = dict(probe=driver.Prepare, navigation=driver.Navigation, filters=driver.Filters,
                      selection=driver.Selection, themes=driver.LifetimeThemes, live=driver.LiveLifetime)
        driver.Check('native Resource Lifetime ' + args.stage, phases[args.stage])
        driver.Check('native composed-window PNG transport', lambda: driver.Snapshot(args.stage))
        return driver.Finish()
    except Exception as error:
        if driver:
            return driver.Finish(error)
        result = dict(status='BLOCKED' if isinstance(error, Blocked) else 'FAIL', error=repr(error), requested_stage=args.stage)
        if not output_existed and args.output.is_dir() and Inside(args.output, kArtifactRoot):
            WriteJson(args.output / 'result.json', result)
        print(json.dumps(result))
        return 3 if isinstance(error, Blocked) else 1


if __name__ == '__main__':
    raise SystemExit(Main())
