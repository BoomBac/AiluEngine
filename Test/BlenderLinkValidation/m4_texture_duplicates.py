"""Read-only durable Texture source/recipe duplication and artifact texel-payload accounting for a stopped isolated run."""
import argparse
from collections import defaultdict
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import zlib


def HashFile(path, offset=0, length=None):
    digest = hashlib.sha256()
    before = path.stat()
    remaining = before.st_size - offset if length is None else length
    with path.open('rb') as stream:
        stream.seek(offset)
        while remaining:
            data = stream.read(min(1024 * 1024, remaining))
            if not data:
                raise ValueError('Unexpected EOF: ' + str(path))
            digest.update(data)
            remaining -= len(data)
    after = path.stat()
    stamp = lambda item: (item.st_size, item.st_mtime_ns, item.st_ctime_ns, item.st_ino)
    if stamp(before) != stamp(after):
        raise ValueError('Input changed during read: ' + str(path))
    return digest.hexdigest()


def Artifact(path):
    with path.open('rb') as source:
        header = source.read(32)
        magic, container, kind, version, count, key, size = struct.unpack('<IHHIIQQ', header)
        if magic != 0x41494C55 or container != 1 or size != path.stat().st_size or count > 1024:
            raise ValueError('Invalid artifact: ' + str(path))
        sections = {}
        for _ in range(count):
            section, flags, offset, length, elements, stride = struct.unpack('<IIQQII', source.read(32))
            if offset < 32 + count * 32 or offset + length > size:
                raise ValueError('Invalid artifact section')
            sections[section] = {'offset': offset, 'bytes': length, 'flags': flags, 'elements': elements, 'stride': stride}
        if kind != 2:
            return None
        if set(sections) != {1, 2, 3} or sections[1]['bytes'] != 25:
            raise ValueError('Unexpected TextureArtifact schema')
        source.seek(sections[1]['offset'])
        desc = source.read(25)
        width, height, depth, mips, arrays, pixel_format, dimension, linear, readable, random_access = struct.unpack('<IIHHHIIBBB', desc)
        return {'path': str(path), 'version': version, 'cache_key': key, 'file_bytes': size,
            'width': width, 'height': height, 'depth': depth, 'mips': mips, 'arrays': arrays, 'format': pixel_format,
            'dimension': dimension, 'linear': bool(linear), 'readable': bool(readable), 'random_access': bool(random_access),
            'texel_payload_bytes': sections[3]['bytes'], 'desc_sha256': hashlib.sha256(desc).hexdigest(), 'sections': sections}


def Resolve(document, reference, assets):
    if reference.startswith('project://'):
        result = assets / reference[len('project://'):]
    elif '://' in reference:
        raise ValueError('Unsupported source mount: ' + reference)
    elif re.match(r'^[a-zA-Z]:[\\/]', reference) or Path(reference).is_absolute():
        result = Path(reference)
    else:
        result = document.parent / reference.replace('\\', '/')
    result = Path(os.path.abspath(result))
    canonical = result.resolve(strict=True)
    if not canonical.is_relative_to(assets.resolve()):
        raise ValueError('Source escaped disposable project assets: ' + str(result))
    if not result.is_file():
        raise ValueError('Texture source is not a file')
    return result


def EncodedDimensions(path):
    with path.open('rb') as source:
        extension = path.suffix.lower()
        if extension in ('.jpg', '.jpeg'):
            if source.read(2) != b'\xff\xd8':
                raise ValueError('Invalid JPEG SOI')
            while source.tell() < path.stat().st_size:
                if source.read(1) != b'\xff':
                    raise ValueError('Invalid JPEG marker')
                marker = source.read(1)
                while marker == b'\xff':
                    marker = source.read(1)
                marker = marker[0]
                if marker in (0xd8, 0xd9) or 0xd0 <= marker <= 0xd7 or marker == 1:
                    continue
                length = struct.unpack('>H', source.read(2))[0]
                if length < 2:
                    raise ValueError('Invalid JPEG segment')
                if marker in (0xc0, 0xc1, 0xc2, 0xc3, 0xc5, 0xc6, 0xc7, 0xc9, 0xca, 0xcb, 0xcd, 0xce, 0xcf):
                    precision, height, width = struct.unpack('>BHH', source.read(5))
                    return width, height, 4, {'source_bit_depth': precision, 'source_header': 'JPEG SOF'}
                if marker == 0xda:
                    break
                source.seek(length - 2, 1)
            raise ValueError('JPEG SOF missing')
        if extension == '.exr':
            magic, version = struct.unpack('<II', source.read(8))
            if magic != 20000630 or version & (0x200 | 0x800 | 0x1000):
                raise ValueError('Unsupported tiled/deep/multipart EXR')
            def ReadString():
                result = bytearray()
                while len(result) <= 255:
                    byte = source.read(1)
                    if byte == b'\0':
                        return bytes(result)
                    if not byte:
                        break
                    result.extend(byte)
                raise ValueError('Invalid EXR header string')
            for _ in range(4096):
                name = ReadString()
                if not name:
                    break
                value_type = ReadString()
                length = struct.unpack('<I', source.read(4))[0]
                if length > 1024 * 1024:
                    raise ValueError('EXR header attribute too large')
                if name == b'dataWindow' and value_type == b'box2i' and length == 16:
                    left, top, right, bottom = struct.unpack('<iiii', source.read(16))
                    return right - left + 1, bottom - top + 1, 16, {'source_header': 'EXR dataWindow'}
                source.seek(length, 1)
            raise ValueError('EXR dataWindow missing')
        if extension != '.png':
            return None
        header = source.read(33)
    if len(header) != 33 or header[:16] != b'\x89PNG\r\n\x1a\n\x00\x00\x00\rIHDR':
        raise ValueError('Invalid PNG IHDR: ' + str(path))
    if zlib.crc32(header[12:29]) != struct.unpack('>I', header[29:33])[0]:
        raise ValueError('Invalid PNG IHDR CRC: ' + str(path))
    width, height, bit_depth, color_type, compression, filtering, interlace = struct.unpack('>IIBBBBB', header[16:29])
    if not (0 < width <= 16384 and 0 < height <= 16384) or compression != 0 or filtering != 0 or interlace not in (0, 1):
        raise ValueError('Unsupported PNG dimensions/encoding')
    return width, height, 4, {'source_bit_depth': bit_depth, 'source_color_type': color_type, 'source_header': 'PNG IHDR CRC verified'}


def EncodedLogicalBytes(path, settings):
    # DecodeExternal converts PNG/JPEG to RGBA8 and EXR to RGBA32F, preserves dimensions, then generates complete mips.
    dimensions = EncodedDimensions(path)
    if dimensions is None:
        return None
    width, height, bytes_per_pixel, source_info = dimensions
    if not (0 < width <= 16384 and 0 < height <= 16384):
        raise ValueError('Unsupported image dimensions')
    level_width, level_height, mip_count, pixel_bytes = width, height, 1, width * height * bytes_per_pixel
    if settings['_generate_mipmap']:
        while level_width > 1 or level_height > 1:
            level_width, level_height = max(1, level_width // 2), max(1, level_height // 2)
            pixel_bytes += level_width * level_height * bytes_per_pixel
            mip_count += 1
    return {'width': width, 'height': height, **source_info, 'bytes_per_pixel': bytes_per_pixel,
        'decoded_base_pixels': width * height, 'mip_count': mip_count, 'texel_payload_bytes': pixel_bytes,
        'method': 'Encoded header plus TextureImporter::DecodeExternal complete-mip rule; no native decode'}


def Main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--stage', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    if args.output.exists():
        raise ValueError('Do not overwrite evidence')
    project = args.stage / 'project'
    assets = project / 'Assets'
    index_path = project / 'Library/AssetDatabase.json'
    index_hash = HashFile(index_path)
    index = json.loads(index_path.read_text(encoding='utf-8'))['assets']
    artifact_by_guid, artifacts = defaultdict(list), []
    for path in (project / 'Library/Artifacts').rglob('*.artifact'):
        info = Artifact(path)
        if info is None:
            continue
        artifacts.append(info)
        guid = re.search(r'([0-9a-fA-F-]{36})\.artifact$', path.name)
        if guid:
            artifact_by_guid[guid.group(1).lower()].append(info)
    paths, groups, rows, unresolved = {}, defaultdict(list), [], []
    for entry in index:
        if entry['type'] != 'Ailu::Render::Texture2D' or not entry['path'].startswith('project://BlenderLiveLink/'):
            continue
        document_path = assets / entry['path'][len('project://'):]
        document = json.loads(document_path.read_text(encoding='utf-8'))
        if document['_header']['_guid'] != entry['guid'] or document['_header']['_asset_type'] != entry['type']:
            raise ValueError('Durable document/catalog identity mismatch')
        try:
            source = Resolve(document_path, document['_file'], assets)
        except (OSError, ValueError) as error:
            unresolved.append({'uri': entry['path'], 'reference': document.get('_file'), 'reason': str(error)})
            continue
        path_key = os.path.normcase(str(source))
        if path_key not in paths:
            paths[path_key] = {'path': str(source), 'canonical_path': str(source.resolve()), 'sha256': HashFile(source),
                               'bytes': source.stat().st_size, 'extension': source.suffix.lower()}
        source_info = paths[path_key]
        settings = document.get('_import_setting')
        if not isinstance(settings, dict):
            raise ValueError('Texture document has no complete import setting')
        canonical = json.dumps(settings, sort_keys=True, separators=(',', ':'), allow_nan=False)
        key = (source_info['sha256'], source_info['extension'], canonical)
        candidates = artifact_by_guid.get(entry['guid'].lower(), [])
        chosen = candidates[0] if len(candidates) == 1 else None
        row = {'asset_guid': entry['guid'], 'uri': entry['path'], 'document': str(document_path), 'document_sha256': HashFile(document_path),
            'source': source_info, 'import_setting': settings, 'setting_sha256': hashlib.sha256(canonical.encode()).hexdigest(),
            'artifact': chosen, 'artifact_candidate_count': len(candidates), 'header_logical_prediction': EncodedLogicalBytes(source, settings)}
        rows.append(row)
        groups[key].append(row)
    duplicate_groups, ambiguous_artifacts = [], []
    all_logical, canonical_logical = 0, 0
    for key, members in groups.items():
        logical = [member['artifact']['texel_payload_bytes'] for member in members if member['artifact']]
        all_logical += sum(logical)
        if len(logical) == len(members) and len(set(logical)) == 1:
            canonical_logical += logical[0]
        else:
            ambiguous_artifacts.extend(member['uri'] for member in members if not member['artifact'])
        if len(members) < 2:
            continue
        signatures = []
        for member in members:
            info = member['artifact']
            if info is None:
                signatures.append(None)
                continue
            source = Path(info['path'])
            signatures.append((info['version'], info['desc_sha256'], HashFile(source, info['sections'][2]['offset'], info['sections'][2]['bytes']),
                               HashFile(source, info['sections'][3]['offset'], info['sections'][3]['bytes'])))
        duplicate_groups.append({'source_sha256': key[0], 'extension': key[1], 'import_setting': members[0]['import_setting'],
            'members': [member['uri'] for member in members], 'source_paths': sorted({member['source']['path'] for member in members}),
            'count': len(members), 'encoded_source_bytes': members[0]['source']['bytes'],
            'predicted_texel_bytes_each': members[0]['header_logical_prediction']['texel_payload_bytes'] if members[0]['header_logical_prediction'] else None,
            'texel_payload_bytes_each': logical[0] if len(logical) == len(members) and len(set(logical)) == 1 else None,
            'artifact_full_signature_equal': all(signature is not None for signature in signatures) and len(set(signatures)) == 1})
    diagnostics = []
    for path in (args.stage / 'diagnostics').glob('*/engine_summary.json'):
        data = json.loads(path.read_text(encoding='utf-8'))
        diagnostics.append({'path': str(path), 'run_id': data['run_id'], 'status': data['status'],
            'decoded_bytes': data.get('counters', {}).get('texture.decoded_bytes'),
            'artifact_staging_bytes': data.get('counters', {}).get('texture.artifact_staging_bytes'),
            'decoded_mips': data.get('counters', {}).get('texture.decoded_mips'),
            'decoded_base_pixels': data.get('counters', {}).get('texture.decoded_pixels'),
            'texture_groups_committed': data.get('counters', {}).get('live_link.texture_group_committed'),
            'texture_decode_count': data.get('phases', {}).get('texture.decode_external', {}).get('count')})
    memory_path = args.stage / 'memory_summary.json'
    memory = json.loads(memory_path.read_text(encoding='utf-8')) if memory_path.exists() else {}
    predicted_rows = [row for row in rows if row['header_logical_prediction']]
    predicted_bytes = sum(row['header_logical_prediction']['texel_payload_bytes'] for row in predicted_rows)
    canonical_predicted_bytes = sum(group[0]['header_logical_prediction']['texel_payload_bytes'] for group in groups.values()
        if group[0]['header_logical_prediction'])
    report = {'status': 'MEASURED' if not unresolved else 'INCONCLUSIVE', 'stage': str(args.stage), 'index_sha256': index_hash,
        'index_unchanged': HashFile(index_path) == index_hash, 'texture_documents': len(rows), 'unique_hashed_source_paths': len(paths),
        'canonical_groups': len(groups), 'duplicate_canonical_groups': len(duplicate_groups),
        'duplicate_document_count': sum(len(group) - 1 for group in groups.values()),
        'per_document_encoded_source_bytes': sum(row['source']['bytes'] for row in rows),
        'unique_path_encoded_bytes': sum(path['bytes'] for path in paths.values()),
        'canonical_encoded_bytes': sum(group[0]['source']['bytes'] for group in groups.values()),
        'durable_artifact_texel_bytes': all_logical, 'canonical_artifact_texel_bytes': canonical_logical,
        'potential_duplicate_texel_bytes': all_logical - canonical_logical if not ambiguous_artifacts else None,
        'encoded_header_prediction': {'supported_documents': len(predicted_rows), 'all_documents_supported': len(predicted_rows) == len(rows),
            'decoded_texel_bytes': predicted_bytes, 'canonical_texel_bytes': canonical_predicted_bytes,
            'potential_duplicate_texel_bytes': predicted_bytes - canonical_predicted_bytes,
            'decoded_mips': sum(row['header_logical_prediction']['mip_count'] for row in predicted_rows),
            'decoded_base_pixels': sum(row['header_logical_prediction']['decoded_base_pixels'] for row in predicted_rows),
            'matches_diagnostics_bytes': [item['decoded_bytes'] == predicted_bytes for item in diagnostics]},
        'all_texture_artifact_files': len(artifacts), 'all_texture_artifact_file_bytes': sum(row['file_bytes'] for row in artifacts),
        'ambiguous_or_missing_artifact_documents': ambiguous_artifacts, 'unresolved_sources': unresolved,
        'diagnostics': diagnostics, 'peak_commit_pressure_ratio': memory.get('peak_commit_pressure_ratio'),
        'duplicate_groups': sorted(duplicate_groups, key=lambda row: (row['texel_payload_bytes_each'] or 0) * (row['count'] - 1), reverse=True),
        'documents': rows, 'input_path_hashes': sorted(paths.values(), key=lambda row: row['path']),
        'limits': ['Stopped incomplete run only. Every distinct resolved input path was fully SHA256 hashed; filenames were not content proof.',
            'Grouping requires exact full serialized import settings plus complete encoded-byte hash and extension.',
            'Duplicate groups additionally compare complete persisted descriptor/subresource/pixel bytes where one artifact matches each durable GUID.',
            'Artifact texel bytes are logical payload, not process private bytes, GPU allocation size or physical residency. Potential savings are not measured after results.',
            'Header logical prediction uses PNG IHDR/JPEG SOF/EXR dataWindow and current DecodeExternal rules, reconciled with aggregate native counters; it does not compare native texel content.',
            'Unindexed pending work and external/transient artifacts are not durable Texture documents. Multiple artifacts for one GUID remain ambiguous.']}
    args.output.write_text(json.dumps(report, indent=2), encoding='utf-8')
    print(json.dumps({key: value for key, value in report.items() if key not in ('documents', 'duplicate_groups', 'input_path_hashes', 'limits',
        'ambiguous_or_missing_artifact_documents')}))


if __name__ == '__main__':
    Main()
