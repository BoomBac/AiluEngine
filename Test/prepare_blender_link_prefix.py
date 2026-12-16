"""Preserve a stopped Blender stream prefix; rewrite only verified dependency paths, never add FullSyncEnd."""
import argparse
import hashlib
import json
import os
import shutil
import struct
from pathlib import Path

HEADER=struct.Struct('<IHHIQ')


def Hash(path):
    digest=hashlib.sha256()
    with path.open('rb') as stream:
        for chunk in iter(lambda:stream.read(1024*1024),b''):
            digest.update(chunk)
    return digest.hexdigest()


def Records(path,allow_tail=False):
    with path.open('rb') as stream:
        while header:=stream.read(HEADER.size):
            if len(header)!=HEADER.size:
                if allow_tail:
                    return
                raise ValueError('Truncated source packet header')
            magic,version,kind,size,sequence=HEADER.unpack(header)
            if magic!=0x4B4C4C41 or version!=1 or size>256*1024*1024:
                raise ValueError('Invalid source packet header')
            payload=stream.read(size)
            if len(payload)!=size:
                if allow_tail:
                    return
                raise ValueError('Truncated source packet payload')
            yield kind,sequence,payload


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source',type=Path,required=True,help='Original complete packets received before production was stopped')
    parser.add_argument('--portable',type=Path,required=True,help='Existing exporter packets_replay.bin; truncated final record is ignored')
    parser.add_argument('--output',type=Path,required=True,help='New directory for self-contained prefix and dependency evidence')
    args=parser.parse_args()
    args.output.mkdir(parents=True,exist_ok=False)
    manifest={'schema_version':1,'status':'INCOMPLETE','full_sync_complete':False,'end_synthesized':False,
              'source':str(args.source.resolve()),'source_sha256':Hash(args.source),
              'portable':str(args.portable.resolve()),'portable_sha256':Hash(args.portable),'dependencies':[]}
    try:
        portable={sequence:json.loads(payload) for kind,sequence,payload in Records(args.portable,True) if kind in (21,26)}
        dependency_dir=args.output/'dependencies'
        dependency_dir.mkdir()
        preserved={}
        content_hashes={}
        content_targets={}
        last_sequence=None
        begin=None
        counts={}
        rewritten=0
        output=args.output/'packets_prefix.bin'
        with output.open('wb') as stream:
            for kind,sequence,payload in Records(args.source):
                if last_sequence is not None and sequence<=last_sequence:
                    raise ValueError('Packet sequence must strictly increase')
                last_sequence=sequence
                if kind==10:
                    if begin is not None:
                        raise ValueError('Prefix contains more than one Begin')
                    begin=json.loads(payload)
                if kind==11:
                    raise ValueError('This tool only prepares incomplete prefixes; source already contains End')
                if begin is None:
                    raise ValueError('Prefix must start with FullSyncBegin')
                if kind in (21,26):
                    value=json.loads(payload)
                    alternate=portable.get(sequence)
                    if alternate is not None:
                        stripped=lambda data:{key:item for key,item in data.items() if not key.endswith('_path')}
                        if stripped(value)!=stripped(alternate):
                            raise ValueError(f'Portable packet {sequence} changed non-path fields')
                    for key,name in list(value.items()):
                        if not key.endswith('_path') or not isinstance(name,str) or not name:
                            continue
                        candidate=Path(alternate.get(key,'')) if alternate is not None else Path(name)
                        if not candidate.is_file():
                            candidate=Path(name)
                        if not candidate.is_file():
                            raise FileNotFoundError(f'Cannot verify dependency for sequence {sequence}: {name}')
                        # Engine texture reuse is keyed by path. Keep distinct original paths distinct even for identical bytes.
                        cache_key=name
                        if cache_key not in preserved:
                            candidate_key=str(candidate.resolve())
                            if candidate_key not in content_hashes:
                                content_hashes[candidate_key]=Hash(candidate)
                            digest=content_hashes[candidate_key]
                            path_identity=hashlib.sha256(name.encode('utf-8')).hexdigest()
                            target=dependency_dir/(path_identity+candidate.suffix)
                            content_key=(digest,candidate.suffix)
                            storage='copied'
                            if content_key in content_targets:
                                try:
                                    os.link(content_targets[content_key],target)
                                    storage='hardlink_shared_bytes_distinct_paths'
                                except OSError:
                                    shutil.copy2(candidate,target)
                            else:
                                shutil.copy2(candidate,target)
                                content_targets[content_key]=target
                            if Hash(target)!=digest:
                                raise ValueError('Preserved dependency hash mismatch')
                            preserved[cache_key]={'source_path':name,'preserved_from':str(candidate),'target':str(target.resolve()),
                                'sha256':digest,'bytes':target.stat().st_size,'storage':storage,'path_identity_sha256':path_identity}
                            manifest['dependencies'].append(preserved[cache_key])
                        value[key]=preserved[cache_key]['target']
                        rewritten+=1
                    payload=json.dumps(value,separators=(',',':')).encode('utf-8')
                stream.write(HEADER.pack(0x4B4C4C41,1,kind,len(payload),sequence))
                stream.write(payload)
                metric=counts.setdefault(str(kind),{'count':0,'bytes':0})
                metric['count']+=1
                metric['bytes']+=len(payload)
        if begin is None:
            raise ValueError('Empty prefix')
        source_paths={item['source_path'] for item in manifest['dependencies']}
        target_paths={item['target'] for item in manifest['dependencies']}
        if len(source_paths)!=len(target_paths):
            raise ValueError('Dependency path identity alias detected')
        camera=args.portable.parent/'camera.json'
        if camera.is_file():
            shutil.copy2(camera,args.output/'camera.json')
        manifest.update(status='PREPARED_PARTIAL',begin=begin,last_sequence=last_sequence,message_types=counts,
            output=str(output.resolve()),output_sha256=Hash(output),output_bytes=output.stat().st_size,rewritten_path_count=rewritten,
            path_identity_audit={'status':'PASS','unique_source_paths':len(source_paths),'unique_target_paths':len(target_paths),
                                 'same_source_path_reuses_same_target':True,'distinct_source_paths_never_share_target':True},
            limitations=['Only complete portable records are used; original received source must contain complete records.',
                        'Different source paths retain different target paths; identical bytes may use distinct hardlink paths.',
                        'No End is synthesized; this is a partial scene workload, never full-scene correctness acceptance.'])
    except Exception as error:
        manifest.update(status='FAIL',error=f'{type(error).__name__}: {error}')
        raise
    finally:
        (args.output/'prefix_manifest.json').write_text(json.dumps(manifest,indent=2),encoding='utf-8')
    print(json.dumps({key:manifest[key] for key in ('status','output','output_sha256','last_sequence','message_types')},indent=2))


if __name__=='__main__':
    main()
