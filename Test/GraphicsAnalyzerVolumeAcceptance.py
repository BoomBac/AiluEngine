"""Native 3D workbench acceptance in one caller-owned private Editor; never launches or saves a scene.

Requires real Fog raw-light and accumulation resources in the selected renderer graph. Missing mip variety is reported, never invented.
Exact volume decoding and noncubic/multi-mip patterns belong to the independent native GPU oracle; these checks exercise the actual UI.
"""
import argparse
import math
from pathlib import Path
import re
import time

from GraphicsAnalyzerPixelPickAcceptance import PixelPickDriver
from GraphicsAnalyzerAcceptance import Blocked, Inside, WriteJson, kArtifactRoot, kWidget


kMode = 'FrameAnalysis.Preview.Volume.Mode'
kStatus = 'FrameAnalysis.Preview.Volume.Status'


class VolumeDriver(PixelPickDriver):
    def ThemeGeometryNames(self):
        return super().ThemeGeometryNames() + (
            'FrameAnalysis.Preview.Volume.Controls', 'FrameAnalysis.Preview.Volume.Mode',
            'FrameAnalysis.Preview.Volume.IndexX', 'FrameAnalysis.Preview.Volume.IndexY', 'FrameAnalysis.Preview.Volume.IndexZ',
            'FrameAnalysis.Preview.Volume.ResetOrbit', 'FrameAnalysis.Preview.Volume.DensityGain', 'FrameAnalysis.Preview.Volume.Status')

    def VolumeState(self):
        text = self.Text(kStatus)
        size = re.match(r'^3D (\d+)x(\d+)x(\d+) \| X(\d+) Y(\d+) Z(\d+) \| ', text)
        camera = re.search(r'\| Camera \(([-\d.]+), ([-\d.]+), ([-\d.]+)\)$', text)
        if not size or not camera:
            raise Blocked('No real 3D selection/volume status is visible')
        return dict(extent=[int(size[index]) for index in (1, 2, 3)], indices=[int(size[index]) for index in (4, 5, 6)],
                    camera=[float(camera[index]) for index in (1, 2, 3)], mode=self.ControlText(kMode), text=text)

    def LiveReady(self):
        def Observed():
            text = self.Text('FrameAnalysis.Preview.Status')
            frame = re.match(r'^Live \| Frame (\d+) \|', text)
            return dict(frame=int(frame[1]), text=text, state=self.VolumeState()) if frame and int(frame[1]) > 0 else None
        return self.Wait(Observed, 'actual selected 3D boundary output is ready', self._args.pixel_timeout)

    def SetIndex(self, axis, value):
        name = 'FrameAnalysis.Preview.Volume.Index' + axis
        element = self.Element(name)
        self.Click(element, 'focus-native-voxel-index-' + axis)
        hwnd = element['host']
        for message, key in ((0x0100, 0x11), (0x0100, 0x41), (0x0101, 0x41), (0x0101, 0x11), (0x0100, 8), (0x0101, 8)):
            self.Message(hwnd, message, key)
        for character in str(value):
            self.Message(hwnd, 0x0102, ord(character))
        self.Message(hwnd, 0x0100, 0x0D)
        self.Message(hwnd, 0x0101, 0x0D)
        index = 'XYZ'.index(axis)
        return self.Wait(lambda: self.VolumeState() if self.VolumeState()['indices'][index] == value else None, 'native voxel index ' + axis)

    def Modes(self):
        items = self.Options(kMode)
        labels = [item['text'] for item in items]
        self.ClosePopup(items[0]['host'])
        if not {'X plane', 'Y plane', 'Z plane'}.issubset(labels):
            raise AssertionError('Real 3D selection is missing an XYZ planar mode')
        return labels

    def LiveVolume(self, query, require_accumulation):
        selection = self.SelectForPick(query)
        labels = self.Modes()
        state = self.VolumeState()
        if require_accumulation and ('Producer: accumulated T' not in state['text'] or 'Volume' in labels):
            raise AssertionError('Accumulation source is not explicitly tagged or incorrectly permits density integration')
        planes = {}
        for axis in 'XYZ':
            self.Choose(kMode, axis + ' plane')
            self.SetIndex(axis, 0)
            first = self.LiveReady()
            maximum = self.VolumeState()['extent']['XYZ'.index(axis)] - 1
            self.SetIndex(axis, maximum)
            last = self.LiveReady()
            label = ('accum' if require_accumulation else 'raw') + '-live-' + axis.lower()
            planes[axis] = dict(first=first, last=last, screenshot=self.Snapshot(label))
        projection = {}
        if 'Orbit slices' in labels:
            self.Choose(kMode, 'Orbit slices')
            self.Wait(lambda: self.Text('FrameAnalysis.Preview.PixelPick').startswith('Projection has no unique voxel'),
                      'projection guidance appears before hovering the image')
            before = self.LiveReady()
            image = self.Element('FrameAnalysis.Preview.Image')
            rect = image['rect']
            center = [rect[0] + rect[2] * .5, rect[1] + rect[3] * .5]
            self.Drag(center, [center[0] + 24., center[1] + 16.], image['host'], 'native-3d-orbit')
            after = self.LiveReady()
            if after['state']['camera'] == before['state']['camera']:
                raise AssertionError('Native orbit did not change the actual camera state')
            self.Wheel(image, 120)
            zoomed = self.LiveReady()
            if zoomed['state']['camera'] == after['state']['camera']:
                raise AssertionError('Native orbit zoom did not change the actual camera state')
            self.MovePoint(center)
            self.Wait(lambda: self.Text('FrameAnalysis.Preview.PixelPick').startswith('Projection has no unique voxel'),
                      'projection does not fabricate a unique voxel')
            self.ClickName('FrameAnalysis.Preview.Volume.ResetOrbit')
            reset = self.LiveReady()
            if reset['state']['camera'] != [-1.25, .845, 1.87]:
                raise AssertionError('Orbit reset did not restore its documented camera position')
            projection = dict(before=before, after=after, zoomed=zoomed, reset=reset,
                              screenshot=self.Snapshot(('accum' if require_accumulation else 'raw') + '-orbit'))
        volume = dict(status='NOT_APPLICABLE', reason='Source is not explicitly producer-tagged as density')
        if 'Volume' in labels:
            if 'Producer: density A' not in state['text']:
                raise AssertionError('Volume mode was offered without explicit producer density semantics')
            self.Choose(kMode, 'Volume')
            self.Wait(lambda: self.Text('FrameAnalysis.Preview.PixelPick').startswith('Projection has no unique voxel'),
                      'density volume guidance appears before hovering the image')
            self.Choose('FrameAnalysis.Preview.DisplayMode', 'RGBA')
            volume = dict(status='READY', actual=self.LiveReady(), screenshot=self.Snapshot('raw-density-volume'))
            gain_control = 'FrameAnalysis.Preview.Volume.DensityGain'
            volume['initial_gain'] = self.ControlText(gain_control)
            volume['gains'] = {}
            def AdvancedGainFrame(previous_frame):
                def Observed():
                    ready = self.LiveReady()
                    return ready if ready['frame'] >= previous_frame + 2 else None
                return self.Wait(Observed, 'density gain published at least two source frames after input', self._args.pixel_timeout)
            try:
                for gain in ('1x', '10x', '100x', '1000x'):
                    previous_frame = self.LiveReady()['frame']
                    self.Choose(gain_control, gain)
                    advanced = AdvancedGainFrame(previous_frame)
                    volume['gains'][gain] = dict(previous_frame=previous_frame, actual=advanced, displayed_gain=self.ControlText(gain_control),
                                                screenshot=self.Snapshot('raw-density-volume-gain-' + gain))
            finally:
                previous_frame = self.LiveReady()['frame']
                self.Choose(gain_control, '100x')
                volume['restored_gain'] = AdvancedGainFrame(previous_frame)
            volume['frozen_gain'] = self.FrozenVolume()
            try:
                self.Choose('FrameAnalysis.Preview.DisplayMode', 'Alpha')
                volume['alpha'] = dict(display_mode=self.ControlText('FrameAnalysis.Preview.DisplayMode'), actual=self.LiveReady(),
                                       screenshot=self.Snapshot('raw-density-volume-alpha'))
            finally:
                self.Choose('FrameAnalysis.Preview.DisplayMode', 'RGBA')
                volume['restored_rgba'] = self.LiveReady()
        mip_items = self.Options('FrameAnalysis.Preview.Mip')
        mips = [item['text'] for item in mip_items]
        self.ClosePopup(mip_items[0]['host'])
        mip = dict(status='NOT_APPLICABLE', reason='Actual renderer Fog texture has one mip', options=mips)
        if len(mips) > 1:
            self.Choose(kMode, 'Z plane')
            self.Choose('FrameAnalysis.Preview.Mip', mips[1])
            other = self.LiveReady()
            self.Choose('FrameAnalysis.Preview.Mip', mips[0])
            mip = dict(status='EXERCISED', selected=mips[1], other=other, restored=self.LiveReady())
        self.Choose(kMode, 'Orbit slices' if 'Orbit slices' in labels else 'Z plane')
        self.LiveReady()
        frozen = self.FrozenVolume()
        self.Choose(kMode, 'Z plane')
        return dict(selection=selection, source=state, offered_modes=labels, planes=planes, orbit=projection, volume=volume, mip=mip, frozen=frozen)

    def FrozenVolume(self):
        self.ClickName('FrameAnalysis.Preview.Freeze')
        try:
            frozen = self.Wait(lambda: self.Text('FrameAnalysis.Preview.Status') if
                               self.Text('FrameAnalysis.Preview.Status').startswith('Frozen | Frame') else None, '3D projection frozen')
            frozen_state = self.VolumeState()
            for name in (kMode, 'FrameAnalysis.Preview.Mip', 'FrameAnalysis.Preview.Volume.IndexX',
                         'FrameAnalysis.Preview.Volume.IndexY', 'FrameAnalysis.Preview.Volume.IndexZ', 'FrameAnalysis.Preview.Volume.ResetOrbit',
                         'FrameAnalysis.Preview.Volume.DensityGain'):
                if self.Element(name).get('enabled', True):
                    raise AssertionError('Frozen 3D source/camera configuration remains interactive: ' + name)
            image = self.Element('FrameAnalysis.Preview.Image')
            rect = image['rect']
            center = [rect[0] + rect[2] * .5, rect[1] + rect[3] * .5]
            self.Drag(center, [center[0] + 12., center[1] + 8.], image['host'], 'frozen-3d-orbit-input')
            self.Wheel(image, 120)
            if self.VolumeState() != frozen_state or self.Text('FrameAnalysis.Preview.Status') != frozen:
                raise AssertionError('Input changed frozen 3D camera/source state or source-frame identity')
            return dict(status=frozen, state=frozen_state, source_camera_controls_disabled=True)
        finally:
            if self.ControlText('FrameAnalysis.Preview.Freeze') == 'Live':
                self.ClickName('FrameAnalysis.Preview.Freeze')
                self.LiveReady()

    def Probe(self, preview, model, label):
        target = [preview['width'] // 2, preview['height'] // 2]
        point = [model['center'][axis] + model['pan'][axis] + (target[axis] + .5 - preview[dimension] * .5) * model['zoom']
                 for axis, dimension in enumerate(('width', 'height'))]
        native = self.MovePoint(point)
        expected = [math.floor((native['logical_point'][axis] - model['center'][axis] - model['pan'][axis]) / model['zoom']
                               + preview[dimension] * .5) for axis, dimension in enumerate(('width', 'height'))]
        volume = self.VolumeState()
        axis = volume['mode'][0]
        index = volume['indices']['XYZ'.index(axis)]
        source = [index, *expected] if axis == 'X' else [expected[0], index, expected[1]] if axis == 'Y' else [*expected, index]
        state = self.Wait(lambda: self.PixelState(), 'actual XYZ voxel hover text')
        if state['display'] != expected or state['source'] != source or state['resampled']:
            raise AssertionError('Planar display did not map to the exact frozen source XYZ voxel')
        if self.PixelIdentity(state) != self.PixelIdentity(preview):
            raise AssertionError('Voxel pick changed the frozen capture identity')
        return dict(label=label, model=model.copy(), pointer=native, expected=expected, expected_source=source, state=state)

    def CapturedVolume(self):
        capture = self.CaptureForPick(self._args.accum_resource)
        before = capture['ready']['preview']
        if self.Modes() != ['X plane', 'Y plane', 'Z plane']:
            raise AssertionError('Captured CPU volume must offer only XYZ planar presentation')
        if self.Element('FrameAnalysis.Preview.Volume.DensityGain').get('enabled', True):
            raise AssertionError('Captured raw voxel data incorrectly exposes editable density gain')
        axes = {}
        for axis in 'XYZ':
            self.Choose(kMode, axis + ' plane')
            self.SetIndex(axis, self.VolumeState()['extent']['XYZ'.index(axis)] // 2)
            preview = self.WaitPixels()['preview']
            if self.PixelIdentity(preview) != self.PixelIdentity(before):
                raise AssertionError('Plane selection changed the stored capture identity')
            extent = self.VolumeState()['extent']
            expected_size = [extent[1], extent[2]] if axis == 'X' else [extent[0], extent[2]] if axis == 'Y' else extent[:2]
            if [preview['width'], preview['height']] != expected_size:
                raise AssertionError('Extracted plane dimensions disagree with actual retained XYZ extents')
            navigation = self.Navigation(preview)
            self.ClickName('FrameAnalysis.Preview.Fit')
            pick = self.Probe(preview, self.ImageModel(preview, True), 'captured-' + axis)
            self.ClickPoint(pick['pointer']['logical_point'], 'lock-frozen-voxel-' + axis)
            locked = self.PixelState()
            self.Choose('FrameAnalysis.Preview.DisplayMode', 'Alpha')
            self.WaitPixels()
            if self.PixelState() != locked:
                raise AssertionError('Alpha visualization changed the raw voxel components')
            self.Choose('FrameAnalysis.Preview.DisplayMode', 'RGBA')
            self.WaitPixels()
            axes[axis] = dict(preview=preview, navigation=navigation, voxel=locked, screenshot=self.Snapshot('captured-plane-' + axis.lower()))
            self.ClickPoint(pick['pointer']['logical_point'], 'unlock-frozen-voxel-' + axis)
        preview = self.WaitPixels()['preview']
        themes = self.PixelThemes(preview)
        return dict(capture=capture, axes=axes, themes=themes, opaque_presentation='GPU/CPU numerical alpha checks are separate from these UI captures')


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--project', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--expected-pid', type=int, required=True)
    parser.add_argument('--expected-executable', type=Path)
    parser.add_argument('--widget', default=kWidget)
    parser.add_argument('--rpc-timeout', type=float, default=20)
    parser.add_argument('--stage', choices=('all', 'live', 'captured'), default='all')
    parser.add_argument('--raw-resource', default='VolumetricLightCurrent')
    parser.add_argument('--accum-resource', default='VolumetricFogAccumTexture')
    parser.add_argument('--graph-prefix', default='SceneCamera')
    parser.add_argument('--pixel-timeout', type=float, default=60)
    parser.add_argument('--max-rows', type=int, default=8)
    args = parser.parse_args()
    args.use_selection, args.boundary, args.allow_partial, args.dock_size = False, 'either', False, None
    args.range, args.max_candidates, args.later_frames = 'Selected mip / slice', 1, 12
    args.small_size, args.camera_name = (1100, 760), 'M2 Preview Camera'
    if args.expected_pid <= 0 or not 1 <= args.max_rows <= 32:
        parser.error('Use positive PID and max-rows 1..32')
    existed, driver = args.output.exists(), None
    try:
        driver = VolumeDriver(args)
        state = driver.Rpc('editor.observe', dict(max_entities=1, max_logs=4))
        if Path(state.get('project_path', '')).resolve() != driver._project:
            raise Blocked('Pinned Editor project differs from selected private project')
        scale = driver.Rpc('editor.content_scale')
        driver._scale = float(scale['scale'])
        driver._report['content_scale'] = scale
        WriteJson(driver._output / 'initial-state.json', state)
        if args.stage in ('all', 'live'):
            driver.Check('native raw Fog 3D preview', lambda: driver.LiveVolume(args.raw_resource, False))
            driver.Check('native accumulated Fog 3D preview', lambda: driver.LiveVolume(args.accum_resource, True))
        if args.stage in ('all', 'captured'):
            driver.Check('native captured Fog XYZ voxels and paired themes', driver.CapturedVolume)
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
