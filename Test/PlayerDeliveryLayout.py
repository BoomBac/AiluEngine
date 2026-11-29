"""Native Player 16:9 layout and scaled Start-button acceptance; never changes package configuration.

Color masks measure rendered widget boundaries, not only image dimensions. A pinned old 1600x900
constant-pixel screenshot must fail the same scaled geometry checks. Visual review remains a separate result.
"""
import sys
sys.dont_write_bytecode = True

import argparse
import ctypes
from ctypes import wintypes
import math
from pathlib import Path
import threading
import time
import traceback

from PIL import Image, ImageChops
from PlayerDeliverySmoke import Fingerprint, PlayerRun, ReadJson, SaveJson
from PlayerDeliveryE2E import BindAuthoring, CheckClosedLogs, HiddenSources, NativeInputRect, OrdinaryInput
from WidgetAuthoringEditorAcceptance import NativeInput


kLegacyMenu = Path('F:/AiluEngine/TestArtifacts/player-delivery-authoring/m5/run-20261128-01/'
                   'e2e-normal-06/probe/captures/menu/session_3/menu_0000.png')
kLegacySha = '51b5bde79a80b590db31caddd176e292f2cc70f90096bdc59ffba4dc2557ed24'
kDesign = {'health': (36, 79, 250, 4), 'dash': (930, 80, 285, 4), 'hud': (18, 16, 1244, 86),
           'menu': (230, 138, 820, 480), 'controls': (140, 678, 1000, 25), 'start': (380, 476, 520, 58)}
kPrinciple = {
    'reference_resolution': [1280, 720], 'sizes': [[1280, 720], [1600, 900], [1920, 1080]],
    'geometry': 'Uniform scale width/1280=height/720; allow at most four design pixels of antialias/raster-edge tolerance.',
    'bars': 'Bright cyan fill bbox must match the scaled Health/Dash position/width; central ROI fill coverage >= 0.65.',
    'hud': 'Blue-gray border must cover >= 0.70 of each expected straight edge; dark panel interior coverage >= 0.60.',
    'menu': 'Cyan-blue border bbox must match all four scaled panel edges; center follows design (640,378), normalized (0.5,0.525).',
    'controls': 'Blue-gray glyph bbox must be in the scaled bottom Controls ROI, start at its authored left anchor, and span >= 0.40 of its width.',
    'settling': 'Only after explicit resize, retain old-size/old-geometry frames; all checks must pass within the original 30s/20-capture limit.',
    'mouse': 'At 1600x900 click scaled Start center (800,631), outside the old fixed-pixel button; require a fresh run_start and Playing snapshot.',
    'scope': 'Generic native capture transport plus frozen Neon pixel geometry; no configuration, gameplay state or fixed-step injection.'}


def ScaledRect(name, scale):
    return [value * scale for value in kDesign[name]]


def ColorMask(image, bounds, blue_excess=0):
    channels = image.convert('RGB').split()
    mask = Image.new('L', image.size, 255)
    for channel, (low, high) in zip(channels, bounds):
        mask = ImageChops.multiply(mask, channel.point(lambda value, a=low, b=high: 255 if a <= value <= b else 0))
    if blue_excess:
        mask = ImageChops.multiply(mask, ImageChops.subtract(channels[2], channels[1]).point(
            lambda value: 255 if value >= blue_excess else 0))
    return mask


def Box(rect, image_size, padding=0):
    x, y, width, height = rect
    return (max(0, math.floor(x - padding)), max(0, math.floor(y - padding)),
            min(image_size[0], math.ceil(x + width + padding)), min(image_size[1], math.ceil(y + height + padding)))


def Coverage(mask, rect):
    cropped = mask.crop(Box(rect, mask.size))
    return cropped.histogram()[255] / (cropped.width * cropped.height) if cropped.width and cropped.height else 0


def Bounds(mask, rect):
    left, top, right, bottom = Box(rect, mask.size)
    found = mask.crop((left, top, right, bottom)).getbbox()
    return [found[0] + left, found[1] + top, found[2] + left, found[3] + top] if found else None


def EdgeCoverage(mask, rect, edge, scale):
    x, y, width, height = rect
    band, inset = max(2, math.ceil(2 * scale)), 20 * scale
    if edge in ('top', 'bottom'):
        edge_y = y if edge == 'top' else y + height - scale
        strip = mask.crop(Box((x + inset, edge_y - band, width - 2 * inset, 2 * band + scale), mask.size))
        collapsed = strip.resize((strip.width, 1), Image.Resampling.BOX)
    else:
        edge_x = x if edge == 'left' else x + width - scale
        strip = mask.crop(Box((edge_x - band, y + inset, 2 * band + scale, height - 2 * inset), mask.size))
        collapsed = strip.resize((1, strip.height), Image.Resampling.BOX)
    return 1 - collapsed.histogram()[0] / (collapsed.width * collapsed.height)


def AnalyzeLayout(png, expected_size):
    with Image.open(png) as source:
        source.load()
        image = source.convert('RGB')
    width, height = expected_size
    scale = width / 1280
    checks = {'png_dimensions': dict(passed=image.size == (width, height), actual=list(image.size), expected=list(expected_size))}
    assert width * 9 == height * 16, 'This acceptance contract covers the three requested 16:9 sizes'
    cyan = ColorMask(image, ((0, 70), (160, 255), (180, 255)))
    for name in ('health', 'dash'):
        rect = ScaledRect(name, scale)
        x, y, w, h = rect
        found = Bounds(cyan, [x - 8 * scale, y - 8 * scale, w + 16 * scale, h + 16 * scale])
        interior = Coverage(cyan, [x + 0.1 * w, y + 0.2 * h, 0.8 * w, 0.6 * h])
        errors = [abs(found[index] - value) for index, value in enumerate((x, y, x + w, y + h))] if found else None
        checks[name] = dict(passed=bool(found and max(errors) <= 4 * scale and interior >= 0.65),
                            expected=rect, actual_bbox=found, edge_errors=errors, interior_fill_coverage=interior)
    hud = ScaledRect('hud', scale)
    border = ColorMask(image, ((8, 38), (32, 80), (45, 110)), 8)
    edges = {edge: EdgeCoverage(border, hud, edge, scale) for edge in ('top', 'bottom', 'left', 'right')}
    x, y, w, h = hud
    dark = ColorMask(image, ((0, 9), (0, 14), (0, 20)))
    background = Coverage(dark, [x + 10 * scale, y + 8 * scale, w - 20 * scale, h - 16 * scale])
    checks['hud_plate'] = dict(passed=min(edges.values()) >= 0.70 and background >= 0.60,
                               expected=hud, straight_edge_coverage=edges, interior_background_coverage=background)
    menu = ScaledRect('menu', scale)
    panel = ColorMask(image, ((0, 60), (100, 205), (145, 245)), 20)
    found = Bounds(panel, [0, 110 * scale, width, height - 110 * scale])
    x, y, w, h = menu
    errors = [abs(found[index] - value) for index, value in enumerate((x, y, x + w, y + h))] if found else None
    center = [(found[0] + found[2]) / 2, (found[1] + found[3]) / 2] if found else None
    checks['menu_panel'] = dict(passed=bool(found and max(errors) <= 4 * scale and abs(center[0] - width / 2) <= 4 * scale),
                                expected=menu, actual_bbox=found, edge_errors=errors, actual_center=center,
                                expected_center=[width / 2, 378 * scale])
    controls = ScaledRect('controls', scale)
    text = ColorMask(image, ((75, 135), (120, 185), (145, 210)), 8)
    found = Bounds(text, [0, height * 0.87, width, height * 0.13])
    x, y, w, h = controls
    inside = bool(found and found[0] >= x - 4 * scale and found[2] <= x + w + 4 * scale and
                  found[1] >= y - 4 * scale and found[3] <= y + h + 4 * scale)
    anchored = bool(found and abs(found[0] - x) <= 4 * scale)
    span = (found[2] - found[0]) / w if found else 0
    checks['bottom_controls'] = dict(passed=inside and anchored and span >= 0.40, expected=controls, actual_glyph_bbox=found,
                                     inside_expected_roi=inside, left_anchor_matches=anchored, glyph_span_fraction=span)
    return dict(passed=all(check['passed'] for check in checks.values()), scale=scale, checks=checks,
                png=str(Path(png).resolve()), png_sha256=Fingerprint(png))


class LayoutRun:
    def __init__(self, run, driver, report):
        self.run, self.driver, self.report = run, driver, report
        self.pending_resize = False
        self.stop = threading.Event()
        self.lost = threading.Event()
        self.watcher = threading.Thread(target=self.WatchForeground, daemon=True)
        self.watcher.start()

    def WatchForeground(self):
        while not self.stop.wait(0.02):
            if self.driver.native.user32.GetForegroundWindow() != self.driver.native.handle:
                self.driver.taken_over = True
                self.lost.set()
                self.report['foreground_lost_unix_ns'] = time.time_ns()
                return

    def Guard(self):
        if self.lost.is_set():
            raise RuntimeError('Foreground was lost; layout input stops without reacquisition')
        self.driver.Foreground()

    def StopWatching(self):
        self.stop.set()
        self.watcher.join(timeout=1)

    def Resize(self, size):
        self.Guard()
        self.pending_resize = True
        native = self.driver.native
        assert isinstance(native, NativeInput)
        self.run._ValidateWindow(int(native.handle))
        native.user32.GetWindowRect.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.RECT)]
        native.user32.SetWindowPos.argtypes = [wintypes.HWND, wintypes.HWND, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int, wintypes.UINT]
        outer, client = wintypes.RECT(), wintypes.RECT()
        assert native.user32.GetWindowRect(native.handle, ctypes.byref(outer))
        assert native.user32.GetClientRect(native.handle, ctypes.byref(client))
        w = size[0] + (outer.right - outer.left) - client.right
        h = size[1] + (outer.bottom - outer.top) - client.bottom
        assert native.user32.SetWindowPos(native.handle, None, outer.left, outer.top, w, h, 0x0014), 'Own-window resize failed'
        deadline = time.monotonic() + 8
        while NativeInputRect(native) != list(size):
            self.Guard()
            assert time.monotonic() < deadline, ('Native client cannot reach the required dimensions', size, NativeInputRect(native))
            time.sleep(0.05)
        self.report.setdefault('resize_operations', []).append(dict(hwnd=int(native.handle), pid=self.run.pid, requested_client=list(size)))

    def CaptureSize(self, size, label):
        deadline, rejected = time.monotonic() + 30, []
        for attempt in range(20):
            self.Guard()
            remaining = deadline - time.monotonic()
            assert remaining > 0, ('Production capture did not adopt the resized window', label, rejected)
            capture = self.run.Capture(label + '-' + str(attempt), timeout=remaining)
            self.Guard()
            actual = [capture['pixels']['width'], capture['pixels']['height']]
            if actual == list(size):
                result = AnalyzeLayout(capture['png'], size)
                result.update(capture=capture, rejected_resize_captures=list(rejected), client_size=NativeInputRect(self.driver.native))
                self.report.setdefault('sizes', {})[label] = result
                if result['passed']:
                    assert result['client_size'] == list(size), 'Native client changed during layout acceptance'
                    self.pending_resize = False
                    self.driver.Observe(label)
                    return capture
                assert self.pending_resize, ('Normal startup geometry is incorrect', label, result['checks'])
                rejected.append(dict(reason='old_geometry_after_explicit_resize', capture=capture, checks=result['checks']))
            else:
                assert self.pending_resize, ('Normal startup capture dimensions are incorrect', label, actual, size)
                rejected.append(dict(reason='old_swapchain_dimensions', capture=capture, actual_size=actual))
            self.report.setdefault('rejected_resize_frames', {})[label] = list(rejected)
        raise TimeoutError('Resized production layout did not settle within the original capture limit')


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('package', 'output', 'verify-tool', 'authoring-report', 'source-project'):
        parser.add_argument('--' + name, type=Path, required=True)
    parser.add_argument('--desktop-module', action='append', default=[], type=Path)
    parser.add_argument('--legacy-menu', type=Path, default=kLegacyMenu)
    args = parser.parse_args()
    authoring = ReadJson(args.authoring_report)
    assert authoring['status'] == 'PASS' and authoring['variant'] == 'normal' and authoring['root_frozen'] and authoring['profiles_empty']
    assert Path(authoring['project']).resolve() == args.source_project.resolve()
    assert authoring['viewport_layout']['mode'] == 'scale_with_screen_size'
    assert Fingerprint(args.legacy_menu) == kLegacySha, 'Legacy negative must use the independently retained fixed-pixel menu capture'
    legacy = AnalyzeLayout(args.legacy_menu, (1600, 900))
    assert not legacy['passed'] and not legacy['checks']['health']['passed'] and not legacy['checks']['dash']['passed'], legacy
    report = dict(status='FAIL', validation_principle=kPrinciple, legacy_negative=legacy, source_restored=False,
                  authoring_report=str(args.authoring_report.resolve()), visual_review='PENDING_PARENT_REVIEW')
    run = driver = layout = None
    try:
        with HiddenSources(args.source_project, report) as hidden:
            run = PlayerRun(args.package, args.output, args.verify_tool, authoring['scene_uri'], hidden, desktop_modules=args.desktop_module)
            try:
                run.PrepareRun()
                binding = BindAuthoring(run, authoring, report)
                report['first_frame'] = run.Initialize()
                run.CheckScriptLog('NEON_READY: menu, native UI, input and sprite simulation initialized')
                driver = OrdinaryInput(run, report, binding)
                layout = LayoutRun(run, driver, report)
                assert NativeInputRect(driver.native) == [1600, 900], 'Normal package must start at its unchanged 1600x900 configuration'
                assert driver.Observe('layout_initial_menu')[1]['mode'] == 'menu'
                layout.CaptureSize((1600, 900), 'initial-1600x900')
                for size in ((1280, 720), (1920, 1080), (1600, 900)):
                    layout.Resize(size)
                    layout.CaptureSize(size, 'resized-' + str(size[0]) + 'x' + str(size[1]))
                layout.Guard()
                assert driver.Observe('before_scaled_start')[1]['mode'] == 'menu'
                before = driver.EventCount('run_start')
                clicked_ms = time.time() * 1000
                rectangle = ScaledRect('start', 1.25)
                driver.native.Click(rectangle)
                layout.Guard()
                _, state = driver.Wait(lambda current: current['mode'] == 'playing' and current['timestamp_unix_ms'] >= clicked_ms,
                                       8, 'mouse_scaled_start')
                assert driver.EventCount('run_start') > before, 'Scaled mouse click did not produce a new run_start event'
                report['mouse_hit_mapping'] = dict(passed=True, client_rect=rectangle, center=[800, 631], pid=run.pid,
                                                   before_run_start=before, after_run_start=driver.EventCount('run_start'),
                                                   playing_time=state['time'], input='NativeInput.Click / SendInput')
                report['playing_capture'] = driver.Capture('scaled_mouse_start_playing')
                layout.Guard()
                layout.StopWatching()
                run.Close()
                CheckClosedLogs(run, report)
                report['status'] = 'PASS'
            finally:
                if layout:
                    layout.StopWatching()
                try:
                    if driver:
                        driver.Finish()
                        if not driver.taken_over and run.process.poll() is None and driver.native.user32.GetForegroundWindow() == driver.native.handle:
                            driver.native.Restore()
                finally:
                    run.Cleanup()
                    report['process'] = run.record
    except Exception:
        report['status'], report['failure'] = 'FAIL', traceback.format_exc()
        raise
    finally:
        if run and run._owns_output:
            SaveJson(args.output / 'layout-report.json', report)
    assert report['status'] == 'PASS' and report['source_restored']
    print('PASS: three native viewport sizes, scaled rendered geometry and scaled mouse Start mapping', flush=True)


if __name__ == '__main__':
    Main()
