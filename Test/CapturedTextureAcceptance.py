"""Native M4 checks against one caller-owned, leased private Editor.

No process is launched, searched for or killed. The shared Driver pins project, PID, executable, pipe server and native input ownership.
Known-color/fence/readback correctness belongs to RhiValidation CAPTURED-TEXTURE. These checks cover the actual native workbench and displayed pixels.
Use a fresh output directory for every invocation. Prepare a real supported access with --use-selection when bounded scanning cannot find one.
"""
import argparse
import hashlib
from pathlib import Path
import re
import time

from GraphicsAnalyzerAcceptance import Blocked, Driver, Inside, WriteJson, kArtifactRoot, kWidget


class CandidateRejected(RuntimeError):
    pass


class CapturedTextureDriver(Driver):
    def __init__(self, args):
        super().__init__(args)
        self._accepted = None
        self._candidate_rejections = []

    def RootState(self):
        text = self.Text('GraphicsAnalyzer.Status')
        images = re.search(r'\| Images (\d+) ready / (\d+) pending / (\d+) unavailable', text)
        staged = self.Text('GraphicsAnalyzer.CaptureConfiguration')
        count = re.search(r'^Staged (\d+) accesses / (\d+) images', staged)
        return dict(status=text, revision=self.CaptureRevision(), images=dict(ready=int(images[1]), pending=int(images[2]),
                    unavailable=int(images[3])) if images else None, staged=staged,
                    staged_accesses=int(count[1]) if count else None, staged_images=int(count[2]) if count else None,
                    mode=self.ControlText('GraphicsAnalyzer.CaptureMode'), source=self.ControlText('GraphicsAnalyzer.Source'),
                    selection=self.Text('GraphicsAnalyzer.Selection'))

    def Scope(self):
        text = self.Text('GraphicsAnalyzer.Selection')
        match = re.search(r'^Pass (\d+) \| Event .*? \| R(\d+) v(\d+) \| (Before|After) access (\d+) \| Mip (\d+) Slice (\d+)', text)
        view = re.search(r'\| V([0-9a-fA-F]+) G(\d+)', self.Text('GraphicsAnalyzer.Status'))
        if match is None or view is None:
            return None
        return dict(pass_record=int(match[1]), resource=int(match[2]), version=int(match[3]), boundary=match[4], access=int(match[5]),
                    mip=int(match[6]), slice=int(match[7]), view=int(view[1], 16), execution=int(view[2]),
                    graph=self.ControlText('GraphicsAnalyzer.Graph'), selection=text,
                    mip_label=self.ControlText('FrameAnalysis.Preview.Mip'), slice_label=self.ControlText('FrameAnalysis.Preview.Slice'))

    @staticmethod
    def ScopeKey(scope):
        return tuple(scope[key] for key in ('view', 'pass_record', 'boundary', 'access', 'mip', 'slice'))

    def ReadyPreview(self):
        text = self.Text('FrameAnalysis.Preview.Status')
        match = re.search(r'^Captured \| Capture (\d+) Frame (\d+) V([0-9a-fA-F]+) G(\d+) \| #(\d+) (Before|After) access (\d+) '
                          r'\| R(\d+) v(\d+) M(\d+) S(\d+) \| (\d+)x(\d+) linear RGBA32F', text)
        if match is None:
            return None
        return dict(status=text, revision=int(match[1]), frame=int(match[2]), view=int(match[3], 16), execution=int(match[4]),
                    pass_record=int(match[5]), boundary=match[6], access=int(match[7]), resource=int(match[8]), version=int(match[9]),
                    mip=int(match[10]), slice=int(match[11]), width=int(match[12]), height=int(match[13]), scope=self.Scope())

    @staticmethod
    def Identity(preview):
        return tuple(preview[key] for key in ('revision', 'frame', 'view', 'execution', 'pass_record', 'boundary', 'access',
                                             'resource', 'version', 'mip', 'slice', 'width', 'height'))

    def Prepare(self):
        self.EnsureOpen()
        self.Choose('GraphicsAnalyzer.Content', 'Resources')
        self.Choose('GraphicsAnalyzer.CaptureMode', 'Selected pass textures')
        for name in ('GraphicsAnalyzer.CaptureMode', 'GraphicsAnalyzer.CaptureRange', 'GraphicsAnalyzer.StageTexture',
                     'GraphicsAnalyzer.ClearStaged', 'GraphicsAnalyzer.CancelCapture', 'GraphicsAnalyzer.StagedTextures'):
            self.Element(name)
        return self.RootState()

    def ClearStaged(self):
        if self.Element('GraphicsAnalyzer.ClearStaged').get('enabled', True):
            self.ClickName('GraphicsAnalyzer.ClearStaged')
        self.Wait(lambda: self.RootState()['staged_accesses'] == 0, 'actual staged queue cleared')

    def Metadata(self):
        initial = self.Prepare()
        self.ClearStaged()
        self.Choose('GraphicsAnalyzer.CaptureMode', 'Metadata only')
        capture = self.CaptureFrame()
        state = self.RootState()
        if state['images'] is not None:
            raise AssertionError('Metadata-only mode unexpectedly published pixel result slots: ' + state['status'])
        return dict(initial_mode=initial['mode'], initial_default_observed=initial['mode'] == 'Metadata only', capture=capture,
                    state=state, copy_oracle='CAPTURED-TEXTURE backend validates zero additional readbacks; UI confirms no pixel results')

    def UseLive(self):
        self.Choose('GraphicsAnalyzer.Source', 'Live')
        if self.ControlText('FrameAnalysis.Preview.Freeze') == 'Live':
            self.ClickName('FrameAnalysis.Preview.Freeze')
        if self._args.graph_prefix and not self._args.use_selection:
            items = self.Options('GraphicsAnalyzer.Graph')
            labels = [item['text'] for item in items if item['text'].startswith(self._args.graph_prefix)]
            self.ClosePopup(items[0]['host'])
            if len(labels) == 1:
                self.Choose('GraphicsAnalyzer.Graph', labels[0])

    def SelectScope(self, wanted):
        for row in self.TableRows('GraphicsAnalyzer.Passes'):
            self.Click(row, 'select-observed-pass-for-exact-scope')
            if not re.match(r'^Pass ' + str(wanted['pass_record']) + r' \|', self.Text('GraphicsAnalyzer.Selection')):
                continue
            for access in self.TableRows('GraphicsAnalyzer.PassAccess'):
                self.Click(access, 'select-observed-access-for-exact-scope')
                scope = self.Scope()
                if scope and (scope['pass_record'], scope['boundary'], scope['access']) == (
                        wanted['pass_record'], wanted['boundary'], wanted['access']):
                    self.Choose('FrameAnalysis.Preview.Mip', wanted['mip_label'])
                    self.Choose('FrameAnalysis.Preview.Slice', wanted['slice_label'])
                    return self.Scope()
        raise Blocked('The captured declaration/access is outside the observed native table viewport; '
                      'preserve the saved chrome and prepare a visible selection')

    def FindCandidate(self, excluded):
        self.UseLive()
        if self._args.use_selection:
            scope = self.Scope()
            if scope is None or self.ScopeKey(scope) in excluded:
                raise Blocked('--use-selection needs a fresh explicit supported live access for this capture mode')
            return scope
        for row in self.TableRows('GraphicsAnalyzer.Passes'):
            self.Click(row, 'scan-native-pass-row')
            for access in self.TableRows('GraphicsAnalyzer.PassAccess'):
                self.Click(access, 'scan-native-access-row')
                scope = self.Scope()
                if scope is None or self.ScopeKey(scope) in excluded or (self._args.boundary != 'either' and
                        scope['boundary'].lower() != self._args.boundary):
                    continue
                try:
                    self.Wait(lambda: self.Text('FrameAnalysis.Preview.Status').startswith('Live | Frame'), 'actual supported live preview', 1.2)
                except AssertionError:
                    continue
                return self.Scope()
        raise Blocked('No supported live texture was visible in the bounded pass/access rows; use a real HDR fixture or --use-selection')

    def WaitPixels(self):
        def Completed():
            root = self.RootState()
            images = root['images']
            if images and images['pending'] == 0:
                if images['unavailable'] and not self._args.allow_partial:
                    raise CandidateRejected(root['status'])
                if images['ready'] == 0:
                    raise CandidateRejected(root['status'])
            preview = self.ReadyPreview()
            if preview:
                return dict(root=root, preview=preview)
            status = self.Text('FrameAnalysis.Preview.Status')
            if 'upload failed' in status.lower():
                raise AssertionError(status)
            return None
        return self.Wait(Completed, 'captured pixels and asynchronous preview upload ready', self._args.pixel_timeout)

    def CaptureMode(self, mode, preferred=None):
        excluded = set()
        for attempt in range(self._args.max_candidates):
            self.UseLive()
            if attempt == 0 and preferred is not None:
                scope = self.SelectScope(preferred)
            else:
                scope = self.FindCandidate(excluded)
            excluded.add(self.ScopeKey(scope))
            self.ClearStaged()
            self.Choose('GraphicsAnalyzer.CaptureRange', self._args.range)
            self.ClickName('GraphicsAnalyzer.StageTexture')
            queued = self.RootState()
            if queued['staged_accesses'] != 1 or not queued['staged_images']:
                self._candidate_rejections.append(dict(mode=mode, attempt=attempt, scope=scope, reason=queued['staged']))
                WriteJson(self._output / 'candidate-rejections.json', self._candidate_rejections)
                continue
            self.Choose('GraphicsAnalyzer.CaptureMode', mode)
            staged_items = self.Options('GraphicsAnalyzer.StagedTextures')
            labels = [item['text'] for item in staged_items]
            self.ClosePopup(staged_items[0]['host'])
            captured = self.CaptureFrame()
            try:
                ready = self.WaitPixels()
            except CandidateRejected as error:
                self._candidate_rejections.append(dict(mode=mode, attempt=attempt, scope=scope, reason=str(error)))
                WriteJson(self._output / 'candidate-rejections.json', self._candidate_rejections)
                continue
            preview = ready['preview']
            if self.ScopeKey(preview) != self.ScopeKey(scope):
                raise AssertionError('Captured preview does not match the frozen View/declaration/access/subresource selection')
            images = ready['root']['images']
            if sum(images.values()) != queued['staged_images']:
                raise AssertionError('Published mip/slice result count differs from the frozen selection range')
            self.ClearStaged()
            cleared = self.WaitPixels()
            if self.Identity(cleared['preview']) != self.Identity(preview):
                raise AssertionError('Editing the next staged queue changed already captured pixels/metadata')
            result = dict(mode=mode, submitted_scope=scope, frozen_labels=labels, queued=queued, capture=captured, ready=ready,
                          staged_clear_did_not_change_capture=True, rejected_candidates=list(self._candidate_rejections))
            self._accepted = result
            self.Snapshot('capture-' + ('thumbnail' if mode == 'Selected thumbnails' else 'full'))
            return result
        raise Blocked('No suitable capture candidate passed within the bound; all rejection reasons were preserved')

    def Capture(self):
        self.Prepare()
        thumbnail = self.CaptureMode('Selected thumbnails')
        full = self.CaptureMode('Selected pass textures', thumbnail['submitted_scope'])
        a, b = thumbnail['ready']['preview'], full['ready']['preview']
        same_scope = self.ScopeKey(a) == self.ScopeKey(b)
        if same_scope and (b['width'] < a['width'] or b['height'] < a['height']):
            raise AssertionError('Full history is smaller than the selected thumbnail of the same subresource')
        return dict(thumbnail=thumbnail, full=full, dimension_comparison_same_scope=same_scope)

    def RequireReady(self):
        self.Prepare()
        preview = self.ReadyPreview()
        if preview is None:
            raise Blocked('This stage requires an already selected ready captured image; run --stage capture first')
        return preview

    def PixelRoi(self, label):
        image = self.Presented(label)
        rect = self.Element('FrameAnalysis.Preview.Image')['rect']
        box = tuple(round(value * self._scale) for value in (rect[0], rect[1], rect[0] + rect[2], rect[1] + rect[3]))
        if min(rect[2:]) < 16 or min(box[:2]) < 0 or box[2] > image.width or box[3] > image.height:
            raise Blocked('Captured preview ROI is empty or clipped; move/resize only the owned Dock before pixel validation')
        payload = image.crop(box).tobytes()
        return dict(rect=rect, box=box, size=[box[2] - box[0], box[3] - box[1]], sha256=hashlib.sha256(payload).hexdigest(), bytes=len(payload))

    @staticmethod
    def SameDisplayedPixels(first, second):
        return first['size'] == second['size'] and first['sha256'] == second['sha256']

    def RestoreCaptured(self, preview):
        self.Choose('GraphicsAnalyzer.Source', 'Captured frame')
        self.Choose('GraphicsAnalyzer.Graph', preview['scope']['graph'])
        self.SelectScope(preview['scope'])
        restored = self.WaitPixels()['preview']
        if self.Identity(restored) != self.Identity(preview):
            raise AssertionError('Restoring Captured resolved a different frame/resource image')
        return restored

    def Preview(self):
        before = self.RequireReady()
        self.ClickName('FrameAnalysis.Preview.Fit')
        first = self.PixelRoi('history-a')
        self.UseLive()
        def LaterFrame():
            match = re.search(r'\| Live \| Frame (\d+) \|', self.Text('GraphicsAnalyzer.Status'))
            return int(match[1]) if match and int(match[1]) >= before['frame'] + self._args.later_frames else None
        later = self.Wait(LaterFrame, 'actual renderer continues for later frames', 15)
        restored = self.RestoreCaptured(before)
        self.ClickName('FrameAnalysis.Preview.Fit')
        second = self.PixelRoi('history-b')
        if not self.SameDisplayedPixels(first, second):
            raise AssertionError('Historical displayed pixels/viewport changed after source pool continued running')
        return dict(before=before, later_live_frame=later, restored=restored, first_roi=first, second_roi=second,
                    displayed_pixels_equal=True, numerical_pattern_oracle='CAPTURED-TEXTURE backend, not these desktop pixels')

    def Channels(self):
        before = self.RequireReady()
        self.Choose('FrameAnalysis.Preview.DisplayMode', 'RGBA')
        self.ClickName('FrameAnalysis.Preview.Fit')
        baseline = self.PixelRoi('channels-rgba')
        evidence = {}
        try:
            for channel in ('Red', 'Green', 'Blue', 'Alpha'):
                self.Choose('FrameAnalysis.Preview.DisplayMode', channel)
                self.Wait(lambda: self.ReadyPreview(), 'captured channel upload ready', self._args.pixel_timeout)
                if self.Identity(self.ReadyPreview()) != self.Identity(before):
                    raise AssertionError('Display channel changed stored image identity')
                evidence[channel] = self.PixelRoi('channel-' + channel.lower())
            self.ClickName('FrameAnalysis.Preview.OneToOne')
            self.Wheel(self.Element('FrameAnalysis.Preview.Image'), 120)
            self.Snapshot('captured-navigation')
        finally:
            self.Choose('FrameAnalysis.Preview.DisplayMode', 'RGBA')
            self.Wait(lambda: self.ReadyPreview(), 'RGBA preview restored', self._args.pixel_timeout)
            self.ClickName('FrameAnalysis.Preview.Fit')
        restored = self.PixelRoi('channels-restored')
        if not self.SameDisplayedPixels(restored, baseline):
            raise AssertionError('RGBA/Fit did not restore original historical displayed pixels')
        return dict(channels=evidence, restored=restored, any_pixels_changed=any(item['sha256'] != baseline['sha256'] for item in evidence.values()),
                    limitation='Uniform/grayscale fixtures may legitimately yield identical channel pixels')

    def Themes(self):
        before = self.RequireReady()
        self._theme = self.Rpc('editor.theme')
        geometry = self.Element('FrameAnalysis.Preview.Image')['rect']
        results = {}
        for index, preset in enumerate(('Light', 'Dark', 'Light')):
            applied = self.Rpc('editor.theme', dict(preset=preset))
            if applied.get('preset') != preset:
                raise AssertionError('Theme pair did not apply')
            time.sleep(.4)
            if self.Element('FrameAnalysis.Preview.Image')['rect'] != geometry or self.Identity(self.RequireReady()) != self.Identity(before):
                raise AssertionError('Theme switch changed captured image identity or preview geometry')
            label = 'captured-theme-' + preset.lower() + '-' + str(index)
            self.Snapshot(label)
            results[label] = dict(theme=applied, preview=self.ReadyPreview())
        return dict(results=results, visual_review='NOT_RUN; inspect the actual paired PNGs')

    def Subresources(self):
        before = self.RequireReady()
        result = {}
        try:
            for control, key in (('FrameAnalysis.Preview.Mip', 'mip'), ('FrameAnalysis.Preview.Slice', 'slice')):
                items = self.Options(control)
                labels = [item['text'] for item in items]
                self.ClosePopup(items[0]['host'])
                current = self.ControlText(control)
                alternatives = [label for label in labels if label != current]
                if not alternatives:
                    result[key] = dict(status='NOT_APPLICABLE', reason='The actual texture has no other subresource')
                    continue
                self.Choose(control, alternatives[0])
                def Observed():
                    ready = self.ReadyPreview()
                    if ready:
                        return dict(status='CAPTURED', preview=ready)
                    text = self.Text('FrameAnalysis.Preview.Status')
                    return dict(status='NOT_RETAINED', reason=text) if text.startswith('Not retained |') else None
                observed = self.Wait(Observed, 'selected captured mip/slice or explicit not-retained state', self._args.pixel_timeout)
                if observed['status'] == 'CAPTURED' and observed['preview'][key] == before[key]:
                    raise AssertionError('Subresource control did not change the captured source identity')
                self.Snapshot('subresource-' + key)
                result[key] = dict(options=labels, selected=alternatives[0], result=observed)
                self.RestoreCaptured(before)
        finally:
            self.RestoreCaptured(before)
        return dict(coverage=result, actual_retained_variants=sum(item.get('result', {}).get('status') == 'CAPTURED' for item in result.values()),
                    fixture='Use a real multirange capture on M2Subresources when retained mip/slice variants are required')

    def Lifecycle(self):
        before = self.RequireReady()
        self.ClickName('FrameAnalysis.Preview.Fit')
        first = self.PixelRoi('before-ready-close')
        closed = self.HideReopen()
        self.Choose('GraphicsAnalyzer.Content', 'Resources')
        after = self.RestoreCaptured(before)
        self.ClickName('FrameAnalysis.Preview.Fit')
        reopened = self.PixelRoi('after-ready-reopen')
        if self.Identity(after) != self.Identity(before) or not self.SameDisplayedPixels(first, reopened):
            raise AssertionError('Closing/reopening the Dock changed the completed captured image')
        self.UseLive()
        scope = self.SelectScope(before['scope'])
        self.ClearStaged()
        self.Choose('GraphicsAnalyzer.CaptureRange', 'Selected mip / slice')
        self.ClickName('GraphicsAnalyzer.StageTexture')
        self.Choose('GraphicsAnalyzer.CaptureMode', 'Selected pass textures')
        previous_revision = self.CaptureRevision()
        self.ClickName('GraphicsAnalyzer.Capture')
        requested = self.RootState()
        pending_observed = bool(requested['images'] and requested['images']['pending']) or not requested['status'].startswith('Ready')
        pending_close = self.HideReopen()
        self.Choose('GraphicsAnalyzer.Content', 'Resources')
        self.Wait(lambda: self.CaptureRevision() > previous_revision, 'new capture survives window closure', self._args.pixel_timeout)
        pending_result = self.WaitPixels()
        self.Snapshot('capture-request-reopened')
        return dict(ready_close=closed, ready_identity=after, ready_pixels_equal=True, request_before_close=requested,
                    pending_observed=pending_observed, requested_scope=scope, pending_close=pending_close, final=pending_result,
                    scope='Window closure does not cancel owned Engine capture; fence lifetime is checked independently by backend oracle')


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--project', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--expected-pid', type=int, required=True)
    parser.add_argument('--expected-executable', type=Path)
    parser.add_argument('--widget', default=kWidget)
    parser.add_argument('--rpc-timeout', type=float, default=20)
    parser.add_argument('--stage', choices=('all', 'metadata', 'capture', 'preview', 'channels', 'subresources', 'themes', 'lifecycle'), default='all')
    parser.add_argument('--use-selection', action='store_true', help='Preserve the caller-selected explicit live access for first capture')
    parser.add_argument('--graph-prefix', default='SceneCamera', help='Unique observed live graph display prefix, for fixture navigation only')
    parser.add_argument('--boundary', choices=('either', 'before', 'after'), default='either')
    parser.add_argument('--range', choices=('Selected mip / slice', 'Remaining mips', 'Remaining slices', 'Remaining mips / slices'),
                        default='Selected mip / slice')
    parser.add_argument('--max-rows', type=int, default=8)
    parser.add_argument('--max-candidates', type=int, default=8)
    parser.add_argument('--later-frames', type=int, default=12)
    parser.add_argument('--pixel-timeout', type=float, default=40)
    parser.add_argument('--allow-partial', action='store_true', help='Allow explicit partial-result fixture cases; unavailable counts remain recorded')
    args = parser.parse_args()
    args.small_size, args.camera_name = (1100, 760), 'M2 Preview Camera'
    if args.expected_pid <= 0 or not 1 <= args.max_rows <= 32 or not 1 <= args.max_candidates <= 32 or args.later_frames < 3:
        parser.error('Use positive PID, bounds1..32 and at least3 later renderer frames')
    existed, driver = args.output.exists(), None
    try:
        driver = CapturedTextureDriver(args)
        observed = driver.Rpc('editor.observe', dict(max_entities=1, max_logs=4))
        if Path(observed.get('project_path', '')).resolve() != driver._project:
            raise Blocked('Pinned Editor project differs from selected private project')
        scale = driver.Rpc('editor.content_scale')
        driver._scale = float(scale['scale'])
        driver._report['content_scale'] = scale
        WriteJson(driver._output / 'initial-state.json', observed)
        methods = dict(metadata=driver.Metadata, capture=driver.Capture, preview=driver.Preview, channels=driver.Channels, subresources=driver.Subresources,
                       themes=driver.Themes, lifecycle=driver.Lifecycle)
        stages = list(methods) if args.stage == 'all' else [args.stage]
        for stage in stages:
            driver.Check('native Captured Texture ' + stage, methods[stage])
        driver.Check('native composed-window PNG transport', lambda: driver.Snapshot('final-' + args.stage))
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
