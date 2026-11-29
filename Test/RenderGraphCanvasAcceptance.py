"""Native M3 Canvas checks against a caller-owned, leased private Editor.

No Editor is launched or discovered. Input uses the pinned session guards in GraphicsAnalyzerAcceptance.
Node/edge points, when supplied, must come from a fresh native capture and use logical client coordinates.
Exact compiled-edge validation belongs to RenderGraphCanvasModelSmoke; PNG transport is not visual acceptance.
"""
import argparse
import json
from pathlib import Path
import re
import time

from GraphicsAnalyzerAcceptance import Blocked, Contains, Driver, Inside, WriteJson, kArtifactRoot, kWidget


class CanvasDriver(Driver):
    def Prepare(self):
        self.Captured()
        self.Choose('GraphicsAnalyzer.Content', 'Graph')
        if self.ControlText('GraphicsAnalyzer.Graph') == 'All frame events':
            items = self.Options('GraphicsAnalyzer.Graph')
            labels = [item['text'] for item in items if item['text'] != 'All frame events']
            self.ClosePopup(items[0]['host'])
            if not labels:
                raise Blocked('Capture contains no graph execution')
            self.Choose('GraphicsAnalyzer.Graph', labels[0])
        self.Element('GraphicsAnalyzer.Canvas')
        self.Element('GraphicsAnalyzer.GraphStatus')
        status = self.ReadStatus()
        if status['total_nodes'] == 0:
            raise Blocked('Select a nonempty captured graph execution before Canvas acceptance')
        return status

    def ReadStatus(self):
        text = self.Text('GraphicsAnalyzer.GraphStatus')
        match = re.search(r'Nodes (\d+)/(\d+) \| Edges (\d+)/(\d+) \| Matches (\d+)/(\d+) \| '
                          r'Zoom ([\d.]+)% \| Pan (-?[\d.]+),(-?[\d.]+) \| Edge (.+)$', text.splitlines()[0])
        if not match:
            raise Blocked('Canvas status is unavailable or reports an invalid snapshot: ' + text)
        values = match.groups()
        paint = re.search(r'Last paint ([\d.]+) ms \| Drawn (\d+) nodes / (\d+) edges', text)
        return dict(text=text, visible_nodes=int(values[0]), total_nodes=int(values[1]), visible_edges=int(values[2]), total_edges=int(values[3]),
                    matched_nodes=int(values[4]), matched_edges=int(values[5]), zoom=float(values[6]), pan=[float(values[7]), float(values[8])],
                    selected_edge=values[9], selection=self.Text('GraphicsAnalyzer.Selection'), capture=self.Text('GraphicsAnalyzer.Status'),
                    canvas=self.Element('GraphicsAnalyzer.Canvas')['rect'],
                    paint=dict(milliseconds=float(paint[1]), nodes=int(paint[2]), edges=int(paint[3])) if paint else None)

    def InputText(self, name, text):
        element = self.Element(name)
        if 'input_text' not in element:
            raise Blocked('Expected observed native InputBlock: ' + name)
        self.Click(element, 'focus-' + name)
        for message, key in ((0x0100, 0x11), (0x0100, 0x41), (0x0101, 0x41), (0x0101, 0x11), (0x0100, 8), (0x0101, 8)):
            self.Message(element['host'], message, key)
            time.sleep(.04)
        for character in text:
            self.Message(element['host'], 0x0102, ord(character))
        self.Wait(lambda: self.Element(name).get('input_text') == text, 'native graph search value')

    def ClickPoint(self, point, label):
        canvas = self.Element('GraphicsAnalyzer.Canvas')
        if not Contains(canvas['rect'], point):
            raise Blocked('Explicit point lies outside current observed Canvas: ' + repr(point))
        self.Click(dict(name=label, host=canvas['host'], rect=[point[0] - .5, point[1] - .5, 1, 1]), label)

    def Selection(self):
        self.Prepare()
        evidence = {}
        if self._args.node_point:
            self.ClickPoint(self._args.node_point, 'native-canvas-node')
            node = self.ReadStatus()
            if not re.search(r'^Pass \d+ \| Event \d+ \|', node['selection']):
                raise AssertionError('Canvas node did not select a captured pass event: ' + node['selection'])
            if self.ControlText('GraphicsAnalyzer.Content') != 'Graph':
                raise AssertionError('Node selection discarded the Graph tab')
            evidence['node'] = node
            self.Snapshot('node-selected')
        if self._args.edge_point:
            self.ClickPoint(self._args.edge_point, 'native-canvas-dependency')
            edge = self.ReadStatus()
            if not re.search(r'^Pass \d+ \| Event \d+ \| R\d+ v\d+ \| (?:Before|After) access \d+', edge['selection']):
                raise AssertionError('Canvas edge did not select exact resource version/access: ' + edge['selection'])
            if self.ControlText('GraphicsAnalyzer.Content') != 'Graph':
                raise AssertionError('Edge selection discarded the Graph tab')
            if not edge['selected_edge'].isdigit():
                raise AssertionError('Dependency click did not retain the exact dependency index')
            evidence['edge'] = edge
            self.Snapshot('edge-selected')
        if not evidence:
            raise Blocked('Selection stage requires --node-point and/or --edge-point from a fresh native capture')
        return evidence

    def Navigation(self):
        before = self.Prepare()
        self.ClickName('GraphicsAnalyzer.GraphFit')
        fitted = self.ReadStatus()
        self.Wheel(self.Element('GraphicsAnalyzer.Canvas'), 240)
        zoomed = self.ReadStatus()
        if fitted['zoom'] == zoomed['zoom']:
            raise AssertionError('Native Canvas wheel did not change observable view state')
        self.Snapshot('zoomed')
        canvas = self.Element('GraphicsAnalyzer.Canvas')
        x, y, width, height = canvas['rect']
        # Middle-button pan is independent of node selection and graph editing.
        start = [x + width * .5, y + height * .5]
        end = [start[0] + min(70, width * .15), start[1] + min(35, height * .1)]
        self.MiddleDrag(start, end, canvas['host'])
        panned = self.ReadStatus()
        if panned['pan'] == zoomed['pan']:
            raise AssertionError('Native middle-button pan did not change observable view state')
        self.Snapshot('panned')
        self.ClickName('GraphicsAnalyzer.GraphFit')
        restored = self.ReadStatus()
        if restored['zoom'] != fitted['zoom'] or restored['pan'] != fitted['pan']:
            raise AssertionError('Fit did not restore the deterministic fitted viewport')
        minimap = None
        if width >= 280 and height - 120 >= 180:
            # Native Canvas defines a 168x108 minimap at right-180, drawable-bottom-120.
            self.ClickPoint([x + width - 150, y + height - 120 - 90], 'native-canvas-minimap')
            minimap = self.ReadStatus()
            if minimap['pan'] == restored['pan']:
                raise AssertionError('MiniMap click did not navigate the Canvas viewport')
            self.Snapshot('minimap')
            self.ClickName('GraphicsAnalyzer.GraphFit')
        return dict(before=before, fitted=fitted, zoomed=zoomed, panned=panned, restored=restored,
                    minimap=minimap, geometry_write_path='none; only Canvas view state changed')

    def MiddleDrag(self, start, end, hwnd):
        unused, x, y, unused_screen = self.Pointer([start[0] - .5, start[1] - .5, 1, 1], hwnd)
        packed = ((y & 65535) << 16) | (x & 65535)
        completed = False
        try:
            self.Message(hwnd, 0x0207, 0x10, packed)
            for step in range(1, 13):
                point = [start[axis] + (end[axis] - start[axis]) * step / 12 for axis in range(2)]
                unused, x, y, unused_screen = self.Pointer([point[0] - .5, point[1] - .5, 1, 1], hwnd)
                packed = ((y & 65535) << 16) | (x & 65535)
                self.Message(hwnd, 0x0200, 0x10, packed)
            completed = True
        finally:
            self.Message(hwnd, 0x0208, 0, packed)
            self._actions.append(dict(action='native-canvas-middle-pan', start=start, end=end, completed=completed, hwnd=hwnd))
            WriteJson(self._output / 'native-actions.json', self._actions)
        time.sleep(.2)

    def Filters(self):
        before = self.Prepare()
        evidence = dict(before=before)
        internal_toggled = False
        try:
            for name, key in (('GraphicsAnalyzer.GraphPassSearch', 'pass'), ('GraphicsAnalyzer.GraphResourceSearch', 'resource')):
                self.InputText(name, 'M3_no_matching_identity_804189')
                filtered = self.ReadStatus()
                if filtered['matched_nodes'] != 0 or filtered['matched_edges'] != 0:
                    raise AssertionError('Nonmatching search retained false matches: ' + name)
                if any(filtered[key] != before[key] for key in ('visible_nodes', 'total_nodes', 'visible_edges', 'total_edges')):
                    raise AssertionError('Search removed upstream/downstream context instead of dimming it')
                evidence[key] = filtered
                self.Snapshot(key + '-filter')
                self.InputText(name, '')
            self.Choose('GraphicsAnalyzer.GraphType', 'Compute')
            evidence['compute'] = self.ReadStatus()
            self.Snapshot('compute-filter')
            self.Choose('GraphicsAnalyzer.GraphType', 'All pass types')
            self.ClickName('GraphicsAnalyzer.GraphInternal')
            internal_toggled = True
            evidence['show_internal'] = self.ReadStatus()
            if any(evidence['show_internal'][key] != before[key] for key in ('total_nodes', 'total_edges')):
                raise AssertionError('Internal display filter changed the underlying snapshot counts')
            self.Snapshot('show-internal')
            self.ClickName('GraphicsAnalyzer.GraphInternal')
            internal_toggled = False
            evidence['restored'] = self.ReadStatus()
        finally:
            self.InputText('GraphicsAnalyzer.GraphPassSearch', '')
            self.InputText('GraphicsAnalyzer.GraphResourceSearch', '')
            self.Choose('GraphicsAnalyzer.GraphType', 'All pass types')
            if internal_toggled:
                self.ClickName('GraphicsAnalyzer.GraphInternal')
        return evidence

    def GraphSwitch(self):
        self.Prepare()
        items = self.Options('GraphicsAnalyzer.Graph')
        labels = [item['text'] for item in items if item['text'] != 'All frame events']
        self.ClosePopup(items[0]['host'])
        if len(labels) < 2:
            raise Blocked('Capture must contain multiple actual graph executions')
        rows = self.TableRows('GraphicsAnalyzer.Passes')
        if not rows:
            raise Blocked('No visible pass row for establishing nonempty selection')
        self.Click(rows[0], 'establish-pass-before-graph-switch')
        selected = self.ReadStatus()
        if not re.search(r'^Pass \d+ \|', selected['selection']):
            raise AssertionError('Could not establish pass selection before switching graphs')
        current = self.ControlText('GraphicsAnalyzer.Graph')
        target = next(label for label in labels if label != current)
        self.Choose('GraphicsAnalyzer.Graph', target)
        switched = self.ReadStatus()
        if re.search(r'^Pass \d+ \|', switched['selection']) or re.search(r'\| R\d+ v\d+ \|', switched['selection']):
            raise AssertionError('Graph switch retained old pass/resource identity')
        self.Snapshot('graph-switched')
        return dict(options=labels, before=selected, selected_target=target, after=switched)

    def CanvasThemes(self):
        self.Prepare()
        self._theme = self.Rpc('editor.theme')
        evidence = {}
        geometry = self.Element('GraphicsAnalyzer.Canvas')['rect']
        for preset in ('Light', 'Dark', 'Light'):
            label = 'theme-' + preset.lower() + '-' + str(len(evidence))
            applied = self.Rpc('editor.theme', dict(preset=preset))
            if applied.get('preset') != preset:
                raise AssertionError('Requested theme pair did not apply')
            time.sleep(.4)
            state = self.ReadStatus()
            if state['canvas'] != geometry:
                raise AssertionError('Canvas geometry changed during Light/Dark round trip')
            evidence[label] = dict(theme=applied, state=state)
            self.Snapshot(label)
        return dict(presets=evidence, visual_review='NOT_RUN; inspect the paired native PNGs')


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--project', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--expected-pid', type=int, required=True)
    parser.add_argument('--expected-executable', type=Path)
    parser.add_argument('--widget', default=kWidget)
    parser.add_argument('--rpc-timeout', type=float, default=15)
    parser.add_argument('--stage', choices=('probe', 'selection', 'navigation', 'filters', 'graphs', 'themes'), default='probe')
    parser.add_argument('--max-rows', type=int, default=8)
    parser.add_argument('--node-point', type=float, nargs=2, metavar=('X', 'Y'))
    parser.add_argument('--edge-point', type=float, nargs=2, metavar=('X', 'Y'))
    args = parser.parse_args()
    args.small_size, args.camera_name, args.use_selection = (1100, 760), 'M2 Preview Camera', False
    if args.expected_pid <= 0 or not 1 <= args.max_rows <= 32:
        parser.error('Use positive expected PID and max-rows 1..32')
    output_existed, driver = args.output.exists(), None
    try:
        driver = CanvasDriver(args)
        state = driver.Rpc('editor.observe', dict(max_entities=1, max_logs=4))
        if Path(state.get('project_path', '')).resolve() != driver._project:
            raise Blocked('Editor project does not match the selected private session')
        scale = driver.Rpc('editor.content_scale')
        driver._scale = float(scale['scale'])
        driver._report['content_scale'] = scale
        WriteJson(driver._output / 'initial-state.json', state)
        stages = dict(probe=driver.Prepare, selection=driver.Selection, navigation=driver.Navigation,
                      filters=driver.Filters, graphs=driver.GraphSwitch, themes=driver.CanvasThemes)
        driver.Check('native Canvas ' + args.stage, stages[args.stage])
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
