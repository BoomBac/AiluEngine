"""Native compact preview/pixel summaries and explicit hover details in a caller-owned private Editor.

Tooltip reads occur only while stationary, with a click-locked pixel. No generic Text/PixelState helper moves the pointer implicitly.
The caller owns Editor lifecycle and the unified Desktop/GPU lease. This script never launches or kills a process or saves a scene.
"""
import argparse
import ctypes
from ctypes import wintypes
import math
from pathlib import Path
import re
import time

from GraphicsAnalyzerFullFrameAcceptance import FullFrameDriver
from GraphicsAnalyzerPixelPickAcceptance import kPixelPattern
from GraphicsAnalyzerAcceptance import Blocked, Inside, WriteJson, kArtifactRoot, kWidget


kStatus = 'FrameAnalysis.Preview.Status'
kPixel = 'FrameAnalysis.Preview.PixelPick'
kShortPixel = re.compile(r'^(Hover|Locked) \((\d+), (\d+)\) = \(([^)]*)\)(?: \|.*)?$')
kTooltipPixel = re.compile(kPixelPattern.pattern.replace(r' \| ', r'(?: \| |\n)'))
kCapturedDetails = re.compile((r'^Captured \| Capture (\d+) Frame (\d+) V([0-9a-fA-F]+) G(\d+) \| #(\d+) (Before|After) '
                               r'access (\d+) \| R(\d+) v(\d+) M(\d+) S(\d+) \| (\d+)x(\d+) linear RGBA32F')
                              .replace(r' \| ', r'(?: \| |\n)'))


class SummaryDriver(FullFrameDriver):
    def Text(self, name):
        return self.Element(name).get('text', '')

    def Tooltip(self, anchor):
        chrome = self.Chrome()
        matches = [widget for widget in chrome['widgets'] if widget['name'] == anchor + '.Tooltip']
        if not matches:
            return None
        if len(matches) != 1 or self.WindowPid(int(matches[0]['native_handle'])) != self._pid:
            raise AssertionError('Summary tooltip is duplicated or belongs to another process')
        if min(matches[0]['rect'][2:]) <= 0:
            return None
        rows = [element for element in matches[0]['elements'] if element['name'] == anchor + '.Details']
        if len(rows) != 1:
            raise AssertionError('Native tooltip has no unique full-details Text element')
        source = self.Element(anchor, self.Widget(chrome))
        host = self.Widget(chrome)
        tooltip_order, host_order = matches[0].get('sort_order'), host.get('sort_order')
        if matches[0]['native_handle'] != host['native_handle']:
            raise AssertionError('Tooltip is not hosted in its actual source native window')
        other_orders = [widget.get('sort_order') for widget in chrome['widgets']
                        if widget['native_handle'] == host['native_handle'] and widget['name'] != anchor + '.Tooltip']
        # Fixed chrome may follow this tooltip without overlapping it; source order is the relevant manager invariant.
        if tooltip_order is None or host_order is None or any(order is None for order in other_orders) or tooltip_order <= host_order:
            raise AssertionError('Tooltip manager order is not above its actual source widget')
        return dict(widget=matches[0], rendered=rows[0]['text'], raw=source.get('tooltip'), caption=source.get('text', ''),
                    source_sort_order=host_order, tooltip_sort_order=tooltip_order, highest_other_sort_order=max(other_orders))

    def FocusedNames(self):
        return sorted((widget['name'], element['name']) for widget in self.Chrome()['widgets']
                      for element in widget['elements'] if element.get('focused'))

    def SnapshotWithoutMovingPointer(self, label):
        from PIL import ImageGrab
        directory = self._output / 'captures' / label
        self.Rpc('render.capture_window', dict(output_directory=str(directory)))
        capture = self.Wait(lambda: self.CaptureStatus(), 'native tooltip PNG transport', 25)
        client, origin = wintypes.RECT(), wintypes.POINT()
        self._user.GetClientRect(self._hwnd, ctypes.byref(client))
        self._user.ClientToScreen(self._hwnd, ctypes.byref(origin))
        for x in (1, client.right // 2, client.right - 2):
            for y in (1, client.bottom // 2, client.bottom - 2):
                hit = self._user.WindowFromPoint(wintypes.POINT(origin.x + x, origin.y + y))
                if self._user.GetAncestor(hit, 2) != self._hwnd:
                    raise Blocked('Presented tooltip window is obscured; external windows are not changed')
        path = self._output / (label + '.presented.png')
        ImageGrab.grab(bbox=(origin.x, origin.y, origin.x + client.right, origin.y + client.bottom), all_screens=True).save(path)
        self.Chrome(label)
        return dict(transport=capture, presented=str(path), pointer_not_moved=True)

    def Details(self, anchor, label=None, caption_may_change=False):
        previous = wintypes.POINT()
        self._user.GetCursorPos(ctypes.byref(previous))
        before = self.FocusedNames()
        foreground = self._user.GetForegroundWindow()
        caption = self.Text(anchor)
        started = time.monotonic()
        try:
            element = self.Element(anchor)
            self.Pointer(element['rect'], element['host'])
            tooltip = self.Wait(lambda: self.Tooltip(anchor), 'actual native summary tooltip appeared', 5)
            elapsed = time.monotonic() - started
            if elapsed < .28:
                raise AssertionError('Fresh tooltip appeared before its intended hover delay')
            if self.FocusedNames() != before or self._user.GetForegroundWindow() != foreground:
                raise AssertionError('Noninteractive summary tooltip changed keyboard/native focus')
            if not caption_may_change and self.Text(anchor) != caption:
                raise AssertionError('Hovering the summary row changed its locked value or caption')
            if tooltip['raw'] is None or re.sub(r'[\s|]+', '', tooltip['rendered']) != re.sub(r'[\s|]+', '', tooltip['raw']):
                raise AssertionError('Actual rendered tooltip lost or changed full details, beyond line/word wrapping')
            result = dict(anchor=anchor, caption_before=caption, caption=tooltip['caption'], full_text=tooltip['raw'],
                          rendered_text=tooltip['rendered'], elapsed=elapsed,
                          geometry=tooltip['widget']['rect'], focus_preserved=True,
                          manager_order=dict(source=tooltip['source_sort_order'], tooltip=tooltip['tooltip_sort_order'],
                                             highest_other_in_same_window=tooltip['highest_other_sort_order'],
                                             limitation='Manager ordering consistency; this field does not prove renderer compositing'))
            if label:
                result['snapshot'] = self.SnapshotWithoutMovingPointer(label)
                result['surface_padding'] = self.CheckSurfacePadding(result['snapshot']['presented'], result['geometry'])
        finally:
            self._user.SetCursorPos(previous.x, previous.y)
        self.Wait(lambda: not any(widget['name'] == anchor + '.Tooltip' for widget in self.Chrome()['widgets']),
                  'summary tooltip unregistered after native pointer leave', 5)
        return result

    def CheckSurfacePadding(self, image_path, geometry):
        from PIL import Image, ImageStat
        x, y, width, height = [round(value * self._scale) for value in geometry]
        inset, strip, side = max(1, round(3 * self._scale)), max(1, round(3 * self._scale)), max(1, round(12 * self._scale))
        bands = [(x + side, y + inset, x + width - side, y + inset + strip),
                 (x + side, y + height - inset - strip, x + width - side, y + height - inset)]
        with Image.open(image_path) as image:
            observations = [dict(box=list(box), mean=ImageStat.Stat(image.convert('RGB').crop(box)).mean,
                                 extrema=[list(pair) for pair in image.convert('RGB').crop(box).getextrema()]) for box in bands]
        # Current B1 tooltip is a solid semantic surface; these blank strips exclude text, border and rounded corners.
        if any(high - low > 3 for observation in observations for low, high in observation['extrema']) or any(
                abs(first - second) > 3 for first, second in zip(observations[0]['mean'], observations[1]['mean'])):
            raise AssertionError('Tooltip blank padding contains underlying text/image or a different surface: ' + repr(observations))
        return dict(bands=observations, max_channel_spread=3, scope='Blank padding only; primary reviews full-frame readability and coverage')

    @staticmethod
    def AssertCompact(text):
        if re.search(r'\b(?:Capture|Frame|access|Preview payload)\b|\bV[0-9a-fA-F]+\b|\bG\d+\b', text):
            raise AssertionError('Identity/payload details still occupy the summary body: ' + text)

    def ResourceSummary(self, query, revision):
        self.Search(query)
        rows = self.TableRows('FrameAnalysis.Resources.Table')
        if not rows:
            raise Blocked('No visible real resource row for ' + query)
        self.Click(rows[0], 'select-real-resource-summary-' + query)
        self.Wait(lambda: self.Text(kStatus).startswith('Captured |'), 'captured summary and upload ready', self._args.pixel_timeout)
        self.AssertCompact(self.Text(kStatus))
        status = self.Details(kStatus)
        match = kCapturedDetails.match(status['full_text'])
        if not match or int(match[1]) != revision:
            raise AssertionError('Status hover did not expose the full original capture identity')
        width, height = int(match[12]), int(match[13])
        self.ClickName('FrameAnalysis.Preview.Fit')
        rect = self.Element('FrameAnalysis.Preview.Image')['rect']
        zoom = max(.1, min(32., min(rect[2] / width, rect[3] / height)))
        center = [rect[0] + rect[2] * .5, rect[1] + rect[3] * .5]
        point = [center[axis] + (.5 - (size % 2) * .5) * zoom for axis, size in enumerate((width, height))]
        native = self.MovePoint(point)
        expected = [math.floor((native['logical_point'][axis] - center[axis]) / zoom + size * .5)
                    for axis, size in enumerate((width, height))]
        short = self.Wait(lambda: kShortPixel.match(self.Text(kPixel)), 'actual compact pixel hover')
        if [int(short[2]), int(short[3])] != expected:
            raise AssertionError('Compact hover coordinates differ from independent image navigation mapping')
        self.AssertCompact(self.Text(kPixel))
        last_sample = self.Details(kPixel, caption_may_change=True)
        last_text = re.sub(r'^Last sampled pixel(?: \| |\n)', '', last_sample['full_text'])
        last_pixel = kTooltipPixel.match(last_text)
        if not last_pixel or last_pixel['mode'] != 'Hover' or last_pixel['values'] != short[4] or (
                [int(last_pixel['display_x']), int(last_pixel['display_y'])] != expected):
            raise AssertionError('Hovering the pixel row lost the actual last sample before any locking click')
        self.ClickPoint(native['logical_point'], 'lock-native-summary-pixel')
        self.Wait(lambda: self.Text(kPixel).startswith('Locked ('), 'pixel summary click locked')
        locked = self.Text(kPixel)
        themes, geometry = {}, None
        for preset in ('Light', 'Dark'):
            self.Rpc('editor.theme', dict(preset=preset))
            time.sleep(.4)
            current = {name: self.Element(name)['rect'] for name in (kStatus, kPixel)}
            if geometry is not None and current != geometry:
                raise AssertionError('Light/Dark changed summary-row geometry')
            geometry = current
            if self.Text(kPixel) != locked:
                raise AssertionError('Theme switch changed the actual locked pixel summary')
            prefix = re.sub(r'\W+', '-', query).strip('-') + '-' + preset.lower()
            status_tip = self.Details(kStatus, prefix + '-status-tooltip')
            pixel_tip = self.Details(kPixel, prefix + '-pixel-tooltip')
            pixel = kTooltipPixel.match(pixel_tip['full_text'])
            if not pixel or pixel['mode'] != 'Locked' or int(pixel['revision']) != revision:
                raise AssertionError('Pixel hover did not expose the full locked capture identity')
            if [int(pixel['display_x']), int(pixel['display_y'])] != expected or pixel['values'] != short[4]:
                raise AssertionError('Pixel tooltip changed the actual sample coordinates or raw/decoded component values')
            if [int(pixel['source_x']), int(pixel['source_y'])] != expected:
                raise AssertionError('Pixel tooltip reports a different full-resolution source coordinate')
            if 'SurfacePrimitiveIdentity' in query and pixel['kind'] != 'exact raw uint':
                raise AssertionError('Integer pixel tooltip lost the exact raw value kind')
            themes[preset] = dict(status=status_tip, pixel=pixel_tip, geometry=current)
        if self.CaptureRevision() != revision:
            raise AssertionError('Native summary/tooltip inspection requested another capture')
        return dict(query=query, width=width, height=height, initial_status=status, last_hover_sample=last_sample,
                    expected=expected, locked=locked, themes=themes)

    def SummaryAcceptance(self):
        self.Prepare()
        self._theme = self.Rpc('editor.theme')
        before_revision = self.CaptureRevision()
        button_tip = self.Details('GraphicsAnalyzer.Capture', 'capture-button-tooltip')
        if not button_tip['full_text'].startswith('Capture the next frame using the selected mode.'):
            raise AssertionError('The real Capture button does not expose its reusable Engine tooltip')
        if self.CaptureRevision() != before_revision:
            raise AssertionError('Hovering the Capture button requested a frame')
        capture = self.CaptureFrame()
        self.SelectCapturedGraph()
        resources = [self.ResourceSummary(query, capture['revision']) for query in self._args.resource]
        self.UseLive()
        self.Search(self._args.resource[0])
        self.Click(self.TableRows('FrameAnalysis.Resources.Table')[0], 'select-real-live-summary-resource')
        self.Wait(lambda: self.Text(kStatus).startswith('Live |'), 'compact Live summary', self._args.pixel_timeout)
        self.AssertCompact(self.Text(kStatus))
        live = self.Details(kStatus, 'live-status-tooltip')
        if not re.match(r'^Live(?: \| |\n)Frame ', live['full_text']):
            raise AssertionError('Live tooltip does not preserve actual source-frame details')
        self.ClickName('FrameAnalysis.Preview.Freeze')
        try:
            self.Wait(lambda: self.Text(kStatus).startswith('Frozen |'), 'compact Frozen summary')
            self.AssertCompact(self.Text(kStatus))
            frozen = self.Details(kStatus, 'frozen-status-tooltip')
            if not re.match(r'^Frozen(?: \| |\n)Frame ', frozen['full_text']):
                raise AssertionError('Frozen tooltip does not preserve its real source-frame details')
        finally:
            self.ClickName('FrameAnalysis.Preview.Freeze')
        self.Choose('GraphicsAnalyzer.Source', 'Captured frame')
        self.Wait(lambda: not self.Text(kStatus).startswith(('Live |', 'Frozen |')), 'Live summary retired after source change')
        if 'Last sampled pixel' in self.Element(kPixel).get('tooltip', '') or self.Text(kPixel).startswith('Locked ('):
            raise AssertionError('Changing source retained a stale sampled/locked pixel tooltip')
        self.Choose('GraphicsAnalyzer.Content', 'Events')
        self.Wait(lambda: not any(widget['name'].endswith('.Tooltip') for widget in self.Chrome()['widgets']),
                  'hiding Resources leaves no tooltip widget')
        self.Choose('GraphicsAnalyzer.Content', 'Resources')
        return dict(button_reuse=button_tip, button_hover_did_not_capture=True, capture=capture, resources=resources, live=live, frozen=frozen,
                    source_change_cleared_sample=True, hidden_resources_have_no_tooltip=True,
                    limitations='Static summary and tooltip checks; prior full-frame GPU/motion acceptance is not rerun here')


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--project', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--expected-pid', type=int, required=True)
    parser.add_argument('--expected-executable', type=Path)
    parser.add_argument('--resource', action='append')
    parser.add_argument('--pixel-timeout', type=float, default=120)
    args = parser.parse_args()
    args.widget, args.stage, args.rpc_timeout, args.max_rows = kWidget, 'summary', 20, 8
    args.graph_prefix, args.use_selection, args.allow_partial = 'SceneCamera', False, True
    args.resource = args.resource or ['ToneMappedColor', '_SurfacePrimitiveIdentity']
    args.dock_size, args.cache_resource = None, None
    existed, driver = args.output.exists(), None
    try:
        driver = SummaryDriver(args)
        driver._scale = float(driver.Rpc('editor.content_scale')['scale'])
        driver.Check('compact native summary rows and actual hover details', driver.SummaryAcceptance)
        return driver.Finish()
    except Exception as error:
        if driver:
            return driver.Finish(error)
        if not existed and args.output.is_dir() and Inside(args.output, kArtifactRoot):
            WriteJson(args.output / 'result.json', dict(status='FAIL', error=repr(error)))
        raise


if __name__ == '__main__':
    raise SystemExit(Main())
