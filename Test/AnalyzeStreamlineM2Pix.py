"""Inspect exported native SR boundary commands; do not infer opaque NGX kernel coverage from replay success."""
import csv
import hashlib
import json
import re
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

sys.dont_write_bytecode = True
from AnalyzeTaaSceneAcceptance import Decode


def Read(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def Require(value, message):
    if not value:
        raise RuntimeError(message)


def Main(root):
    run = Read(root / 'run-summary.json')
    Require(run['DriverExitCode'] == run['EditorExitCode'] == 0 and not run['ForcedTermination'], 'Unclean capture process exit')
    Require(all(item['Restored'] for item in Read(root / 'workspace-integrity.json')), 'Workspace restoration failed')
    capture, replay = Read(root / 'native_capture.json'), Read(root / 'replay/run-summary.json')
    digest = hashlib.sha256((root / 'dlss.wpix').read_bytes()).hexdigest().upper()
    Require(replay['ExitCode'] == 0 and replay['CaptureSHA256'] == digest == capture['sha256'].upper(), 'Replay capture mismatch/failure')
    log = (root / 'FileAppender_log.txt').read_text(encoding='utf-8-sig', errors='replace')
    Require('PIX capture ended:' in log and re.search(r'DlssDispatch .* result=0 ', log), 'No actual PIX/DLSS success')
    with (root / 'replay/events.csv').open(encoding='utf-8-sig', newline='') as stream:
        events = [dict((key.strip(), value.strip()) for key, value in row.items()) for row in csv.DictReader(stream)]
    markers = {event['Name']: event['Queue ID'] for event in events}
    for name in ['SuperResolutionFallbackSeed', 'SuperResolutionEvaluate', 'SuperResolutionRestorePreExposure', 'ToneMapping', 'FinalBlit']:
        Require(name in markers, 'Missing actual native marker: ' + name)
    cpp = (root / 'cpp-export/CommandLists_000.cpp').read_text(encoding='utf-8-sig')
    resources = (root / 'cpp-export/CreateAndInitResources_000.cpp').read_text(encoding='utf-8-sig')
    begin = cpp.index('LR"(SuperResolutionEvaluate)"')
    restore = cpp.index('LR"(SuperResolutionRestorePreExposure)"')
    transitions = [(match.start(), int(match[1]), match[2], match[3]) for match in re.finditer(
        r'Transition\(GetResource\((\d+)\).Get\(\), ([^,]+), ([^,]+),', cpp)]
    read_state = 'D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE'
    after_sdk = [item for item in transitions if begin < item[0] < restore]
    inputs = [item[1] for item in after_sdk if item[2] == read_state and item[3] == 'D3D12_RESOURCE_STATE_COMMON']
    outputs = [item[1] for item in after_sdk if item[2] == 'D3D12_RESOURCE_STATE_UNORDERED_ACCESS' and item[3] == read_state]
    Require(len(inputs) == 3 and len(outputs) == 1, 'SR boundary resource count/state mismatch')
    resource_info = []
    for resource_id in inputs + outputs:
        function = resources.index(f'void CreateAndInitResource_{resource_id}()')
        desc = re.search(r'D3D12_RESOURCE_DESC resourceDesc = \{ ([^;]+);', resources[function:])[1]
        entry = [item for item in transitions if item[0] < begin and item[1] == resource_id][-1]
        expected = read_state if resource_id in inputs else 'D3D12_RESOURCE_STATE_UNORDERED_ACCESS'
        Require(entry[3] == expected, 'Native resource did not enter SDK in the declared state')
        resource_info.append({'resource_id': resource_id, 'description': desc, 'entry': expected,
                              'exit_transition': next(item[3] for item in after_sdk if item[1] == resource_id)})
    descriptions = [item['description'] for item in resource_info if item['resource_id'] in inputs]
    for format_name in ['DXGI_FORMAT_R32_FLOAT', 'DXGI_FORMAT_R16G16B16A16_FLOAT', 'DXGI_FORMAT_R11G11B10_FLOAT']:
        Require(any(format_name in desc for desc in descriptions), 'Unexpected input format')
    post = cpp[restore:]
    draw = post.index('->DrawIndexedInstanced(')
    bindings = ['RSSetScissorRects', 'RSSetViewports', 'OMSetRenderTargets', 'SetGraphicsRootSignature', 'SetPipelineState',
                'IASetPrimitiveTopology', 'SetDescriptorHeaps', 'SetGraphicsRootDescriptorTable', 'IASetIndexBuffer']
    Require(all('->' + name + '(' in post[:draw] for name in bindings), 'Post-SDK fullscreen draw state was not rebound')
    vendor_event = next(event for event in events if 'nv.ngx.dlss.Evaluate' in event['Name'])
    vendor_index = int(vendor_event['Queue ID'])
    visible_vendor = [event['Name'] for event in events if event['Parent'] == str(vendor_index)]
    # PIX CLI cannot encode R11G11B10 directly as PNG; export the exact Draw's DDS and apply the engine capture transfer function.
    file = root / 'replay/final_draw.dds'
    data = file.read_bytes()
    width, height = np.frombuffer(data, dtype='<u4', offset=16, count=1)[0], np.frombuffer(data, dtype='<u4', offset=12, count=1)[0]
    linear = Decode(file, 26, int(width), int(height))
    mapped = np.maximum(linear, 0) / (1 + np.maximum(linear, 0))
    encoded = np.where(mapped <= .0031308, mapped * 12.92, 1.055 * mapped ** (1 / 2.4) - .055)
    png = np.clip(np.floor(encoded * 255 + .5), 0, 255).astype(np.uint8)
    Require(png.mean() > 1 and png.max() > 32, 'Replay final resource is empty')
    Image.fromarray(png).save(root / 'replay/final_draw_view.png')
    panels = []
    comparisons = []
    for name in ['dlss_before', 'dlss_after']:
        manifest_path = next((root / name).glob('session_*/capture.json'))
        manifest = Read(manifest_path)
        frame = sorted(manifest['frames'], key=lambda item: item['capture_index'])[-1]
        actual = np.asarray(Image.open(manifest_path.parent / frame['file']).convert('RGB'))
        Require(actual.shape == png.shape, 'Replay/live dimensions differ')
        difference = actual.astype(float) - png.astype(float)
        comparisons.append({'live': name, 'rgb8_rms': float(np.sqrt(np.mean(difference ** 2))),
                            'p99': float(np.percentile(abs(difference), 99))})
        panels.append((name, actual))
    panels.append(('PIX replay final Draw', png))
    sheet = Image.new('RGB', (480 * 3, 304), '#202020')
    for index, (name, array) in enumerate(panels):
        thumbnail = Image.fromarray(array); thumbnail.thumbnail((480, 280))
        sheet.paste(thumbnail, (index * 480, 24)); ImageDraw.Draw(sheet).text((index * 480 + 4, 4), name, fill='white')
    sheet.save(root / 'pix-review.png')
    visual_equivalence = all(item['rgb8_rms'] <= 1 and item['p99'] <= 2 for item in comparisons)
    report = {'host_boundary_passed': True, 'capture_sha256': digest, 'binaries': run['Binaries'], 'resources': resource_info,
              'post_sdk_bindings': bindings, 'visible_vendor_children': visible_vendor,
              'visible_vendor_dispatches': sum('Dispatch' in name for name in visible_vendor), 'replay_live_comparisons': comparisons,
              'replay_visual_equivalence': 'PASS' if visual_equivalence else 'FAIL',
              'replay_visual_threshold': 'RGB8 RMS <= 1 and P99 <= 2; fixed SceneView pose, compared with live before/after frames',
              'limitations': ['Native NGX dispatch internals are not exposed by this export. Successful playback is not algorithm/kernel certification.',
                             'PIX debug-layer playback exited successfully but exports no InfoQueue counts; separate live GBV is authoritative.',
                             'This actual fullscreen draw uses neither vertex buffers nor dynamic blend factors; arbitrary callbacks remain an M1 gate.']}
    (root / 'pix-analysis.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
    print(json.dumps({key: value for key, value in report.items() if key not in ['resources', 'visible_vendor_children', 'binaries']}))


if __name__ == '__main__':
    Main(Path(sys.argv[1]))
