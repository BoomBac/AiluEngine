"""Native preview-column checks in one caller-owned private Editor; never launches or kills a process.

Use --stage layout for paired Light/Dark geometry and actual screenshots. Live/captured stages select real filtered resource/access rows.
Format names are reviewed in the resource-table screenshots; numerical R11/R32 decoding belongs to the separate GPU fixture oracle.
"""
import argparse
from pathlib import Path
import time

from CapturedTextureAcceptance import CapturedTextureDriver
from GraphicsAnalyzerAcceptance import Blocked, Inside, WriteJson, kArtifactRoot, kWidget


kPreviewControls = ('FrameAnalysis.Preview.Mip', 'FrameAnalysis.Preview.Slice', 'FrameAnalysis.Preview.DisplayMode',
                    'FrameAnalysis.Preview.Exposure', 'FrameAnalysis.Preview.ColorSpace', 'FrameAnalysis.Preview.Freeze',
                    'FrameAnalysis.Preview.Thumbnails', 'FrameAnalysis.Preview.AllLive', 'FrameAnalysis.Preview.CaptureAll',
                    'FrameAnalysis.Preview.Pin', 'FrameAnalysis.Preview.Fit', 'FrameAnalysis.Preview.OneToOne', 'FrameAnalysis.Preview.Image')
kPreviewText = ('FrameAnalysis.Preview.Status', 'FrameAnalysis.Resources.LogicalLifetime')
kResourceControls = ('FrameAnalysis.Resources.Search', 'FrameAnalysis.Resources.Table', 'FrameAnalysis.Resources.Accesses')


def ContainsRect(outer, inner, tolerance=1):
    return (inner[0] >= outer[0] - tolerance and inner[1] >= outer[1] - tolerance and
            inner[0] + inner[2] <= outer[0] + outer[2] + tolerance and inner[1] + inner[3] <= outer[1] + outer[3] + tolerance)


def ImageInteriorSanity(image):
    if min(image.size) <= 16:
        raise AssertionError('Presented native window is too small to inspect its interior')
    box = (8, 8, image.width - 8, image.height - 8)
    extrema = image.convert('RGBA').crop(box).getextrema()
    return dict(size=list(image.size), interior_box=list(box), channel_extrema=[list(channel) for channel in extrema],
                uniform=all(minimum == maximum for minimum, maximum in extrema), border_excluded_pixels=8)


class PreviewLayoutDriver(CapturedTextureDriver):
    def Snapshot(self, label):
        result = super().Snapshot(label)
        try:
            from PIL import Image
        except ImportError as error:
            raise Blocked('Presented image sanity requires existing Pillow; this driver does not install dependencies') from error
        path = self._output / (label + '.presented.png')
        with Image.open(path) as image:
            sanity = ImageInteriorSanity(image)
        sanity['path'] = str(path)
        self._report.setdefault('image_sanity', {})[label] = sanity
        WriteJson(self._output / (label + '.image-sanity.json'), sanity)
        result['image_sanity'] = sanity
        if sanity['uniform']:
            raise AssertionError('Presented native window interior is completely uniform; transport/state observations cannot validate visible UI: '
                                 + str(path))
        return result

    def Geometry(self):
        widget = self.Widget()
        pane = self.Element('FrameAnalysis.Preview.Pane', widget)['rect']
        root = self.Element('FrameAnalysis.Resources', widget)['rect']
        if min(pane[2:]) < 80 or not ContainsRect(root, pane):
            raise AssertionError('Preview pane is empty or outside the real Resources root')
        controls = {name: self.Element(name, widget)['rect'] for name in kPreviewControls}
        overflow = {name: rect for name, rect in controls.items() if not ContainsRect(pane, rect)}
        if overflow:
            WriteJson(self._output / 'preview-overflow.json', dict(pane=pane, controls=overflow))
            raise Blocked('Preview controls require horizontal scrolling at the current native size; enlarge the owned Analyzer or use --dock-size')
        text = {name: self.Element(name, widget)['rect'] for name in kPreviewText}
        for name, rect in text.items():
            # Long selectable status text intentionally scrolls horizontally; its viewport belongs to the right column.
            if abs(rect[0] - pane[0]) > 2 or rect[1] < pane[1] - 1 or rect[1] + rect[3] > pane[1] + pane[3] + 1:
                raise AssertionError('Preview status/lifetime is outside the preview column: ' + name)
        resources = {name: self.Element(name, widget)['rect'] for name in kResourceControls}
        for name, rect in resources.items():
            if min(rect[2:]) <= 0 or rect[0] + rect[2] > pane[0] + 1 or not ContainsRect(root, rect):
                raise AssertionError('Resource search/table consumes the preview column: ' + name)
        search = resources['FrameAnalysis.Resources.Search']
        if abs(search[1] - pane[1]) > 2:
            raise AssertionError('Preview headers still consume full-width height above the left resource search/table')
        return dict(pane=pane, resources=resources, controls=controls, text=text, root=root)

    def Layout(self):
        self.Prepare()
        if self._args.dock_size:
            self._dock_restore = self.AnalyzerDock()
            self.ResizeDock(self._args.dock_size)
        self._theme = self.Rpc('editor.theme')
        baseline, results = None, {}
        for index, preset in enumerate(('Light', 'Dark', 'Light')):
            theme = self.Rpc('editor.theme', dict(preset=preset))
            if theme.get('preset') != preset:
                raise AssertionError('Requested actual Editor theme did not apply')
            time.sleep(.4)
            geometry = self.Geometry()
            if baseline is None:
                baseline = geometry
            elif geometry != baseline:
                raise AssertionError('Light/Dark preview/resource controls changed their arranged geometry')
            label = 'preview-column-' + preset.lower() + '-' + str(index)
            results[label] = dict(theme=theme, geometry=geometry, snapshot=self.Snapshot(label), state=self.RootState())
        return dict(results=results, visual_review='NOT_RUN; inspect paired native presented PNGs', fake_overlay=False)

    def Search(self, query):
        element = self.Element('FrameAnalysis.Resources.Search')
        self.Click(element, 'focus-native-resource-search')
        hwnd = element['host']
        for message, key in ((0x0100, 0x11), (0x0100, 0x41), (0x0101, 0x41), (0x0101, 0x11), (0x0100, 8), (0x0101, 8)):
            self.Message(hwnd, message, key)
        for character in query:
            self.Message(hwnd, 0x0102, ord(character))
        self.Wait(lambda: self.Element('FrameAnalysis.Resources.Search').get('input_text') == query, 'native resource search applied')

    def SelectResourceAccess(self, query):
        self.Prepare()
        self.UseLive()
        self.Search(query)
        attempts = []
        # Table chrome exposes viewport capacity, not the filtered row count. Never click guessed empty rows:
        # selecting the first real resource already resolves an actual explicit access through the workbench model.
        for row in self.TableRows('FrameAnalysis.Resources.Table')[:1]:
            self.Click(row, 'select-filtered-real-resource')
            scope = self.Scope()
            if scope is None:
                break
            try:
                self.Wait(lambda: self.Text('FrameAnalysis.Preview.Status').startswith('Live | Frame'), 'real live preview ready', 4)
            except AssertionError:
                attempts.append(dict(scope=scope, status=self.Text('FrameAnalysis.Preview.Status')))
                break
            return dict(query=query, scope=self.Scope(), status=self.Text('FrameAnalysis.Preview.Status'), rejected=attempts,
                        routing='First filtered real resource; model-resolved explicit access; no guessed empty access rows')
        label = ''.join(character if character.isalnum() else '_' for character in query)[:64]
        WriteJson(self._output / ('resource-' + label + '-rejections.json'), attempts)
        raise Blocked('No ready real access for filtered resource within the visible native bound: ' + query)

    def Controls(self, captured):
        initial = self.Scope()
        options = self.Options('FrameAnalysis.Preview.Mip')
        mips = [item['text'] for item in options]
        self.ClosePopup(options[0]['host'])
        choices = [mips[1], mips[0]] if len(mips) > 1 and not captured else [self.ControlText('FrameAnalysis.Preview.Mip')]
        for choice in choices:
            self.Choose('FrameAnalysis.Preview.Mip', choice)
            if captured:
                self.WaitPixels()
            else:
                self.Wait(lambda: self.Text('FrameAnalysis.Preview.Status').startswith('Live | Frame'), 'native mip preview ready')
        for channel in ('Red', 'RGBA'):
            self.Choose('FrameAnalysis.Preview.DisplayMode', channel)
            if captured:
                self.WaitPixels()
            else:
                self.Wait(lambda: self.Text('FrameAnalysis.Preview.Status').startswith('Live | Frame'), 'native channel preview ready')
        self.ClickName('FrameAnalysis.Preview.OneToOne')
        self.ClickName('FrameAnalysis.Preview.Fit')
        return dict(initial=initial, final=self.Scope(), mip_options=mips, native_mip_choices=choices,
                    multiple_mips_exercised=len(choices) > 1, channels=['Red', 'RGBA'], buttons=['1:1', 'Fit'])

    def LiveResources(self):
        results = []
        for index, query in enumerate(self._args.resource):
            selection = self.SelectResourceAccess(query)
            controls = self.Controls(False)
            results.append(dict(selection=selection, controls=controls, geometry=self.Geometry(),
                                snapshot=self.Snapshot('live-resource-' + str(index))))
        return dict(resources=results, numerical_format_oracle='Separate GPU fixture; resource format column requires screenshot review')

    def CapturedResources(self):
        results = []
        for index, mode in enumerate(('Selected thumbnails', 'Selected pass textures')):
            selected = self.SelectResourceAccess(self._args.resource[0])
            self._args.use_selection = True
            capture = self.CaptureMode(mode)
            controls = self.Controls(True)
            results.append(dict(selected=selected, capture=capture, controls=controls, geometry=self.Geometry(),
                                snapshot=self.Snapshot('retained-resource-' + str(index))))
        return dict(results=results)


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--project', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--expected-pid', type=int, required=True)
    parser.add_argument('--expected-executable', type=Path)
    parser.add_argument('--widget', default=kWidget)
    parser.add_argument('--rpc-timeout', type=float, default=20)
    parser.add_argument('--stage', choices=('layout', 'live', 'captured', 'all'), default='layout')
    parser.add_argument('--dock-size', type=int, nargs=2, metavar=('WIDTH', 'HEIGHT'), help='Optional native floating-Dock resize, restored afterward')
    parser.add_argument('--resource', action='append', help='Actual resource search query; repeat for R11/R32 renderer outputs')
    parser.add_argument('--graph-prefix', default='SceneCamera')
    parser.add_argument('--max-rows', type=int, default=8)
    parser.add_argument('--pixel-timeout', type=float, default=40)
    args = parser.parse_args()
    args.resource = args.resource or ['CameraColor']
    args.use_selection, args.boundary, args.allow_partial = False, 'either', False
    args.range, args.max_candidates, args.later_frames = 'Selected mip / slice', 1, 12
    args.small_size, args.camera_name = (1100, 760), 'M2 Preview Camera'
    if args.expected_pid <= 0 or not 1 <= args.max_rows <= 32 or (args.dock_size and min(args.dock_size) < 400):
        parser.error('Use positive PID, max-rows 1..32 and native Dock dimensions >=400')
    existed, driver = args.output.exists(), None
    try:
        driver = PreviewLayoutDriver(args)
        state = driver.Rpc('editor.observe', dict(max_entities=1, max_logs=4))
        if Path(state.get('project_path', '')).resolve() != driver._project:
            raise Blocked('Pinned Editor project differs from selected private project')
        scale = driver.Rpc('editor.content_scale')
        driver._scale = float(scale['scale'])
        driver._report['content_scale'] = scale
        WriteJson(driver._output / 'initial-state.json', state)
        methods = dict(layout=driver.Layout, live=driver.LiveResources, captured=driver.CapturedResources)
        for stage in methods if args.stage == 'all' else [args.stage]:
            driver.Check('native preview-column ' + stage, methods[stage])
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
