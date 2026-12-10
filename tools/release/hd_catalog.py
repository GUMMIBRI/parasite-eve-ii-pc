"""Build a PE1-format ZIP and versioned download catalog from PE2 runtime atlases."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
from pathlib import Path
import re
import zipfile

from PIL import Image


def checksum(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def verify_atlas(path):
    stem = path.stem
    material = payload / (stem + '.webp')
    reference = payload / (stem + '.ref.png')
    with Image.open(path) as source, Image.open(material) as hd, Image.open(reference) as ref:
        w, h = source.size
        if hd.format != 'WEBP' or ref.format != 'PNG' or hd.size != (w, h//2) or ref.size != hd.size:
            raise ValueError(f'Invalid atlas dimensions or encoding: {stem}')
        source = source.convert('RGBA')
        hd = hd.convert('RGBA')
        pixels = ref.convert('RGBA').tobytes()
        if pixels != source.crop((0, h//2, w, h)).tobytes():
            raise ValueError(f'Reference changed: {stem}')
        if hd.getchannel('A').tobytes() != source.crop((0, 0, w, h//2)).getchannel('A').tobytes():
            raise ValueError(f'Coverage changed: {stem}')
        digest = hashlib.sha256(hd.tobytes())
        digest.update(pixels)
    return dict(key=stem, file=material.name, atlas_sha256=checksum(material),
                reference_file=reference.name, reference_sha256=checksum(reference),
                pixel_sha256=digest.hexdigest())


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('payload', type=Path)
    parser.add_argument('site', type=Path)
    parser.add_argument('version')
    args = parser.parse_args()
    payload = args.payload
    if not re.fullmatch(r'[0-9]+(?:\.[0-9]+){1,2}', args.version):
        parser.error('Expected dotted numeric pack version')
    args.site.mkdir(parents=True, exist_ok=True)
    descriptors = sorted(p for p in args.source.iterdir() if p.suffix in {'.pe2bg','.pe2fg'})
    extras = []
    for path in descriptors:
        digest = checksum(path)
        if checksum(payload / path.name) != digest:
            raise ValueError(f'Descriptor changed: {path.name}')
        extras.append(dict(file=path.name, sha256=digest, kind=path.suffix[1:]))
    with ThreadPoolExecutor(max_workers=6) as pool:
        atlases = list(pool.map(verify_atlas, sorted(args.source.glob('*.png'))))
    manifest = dict(version=args.version, image_format='webp', atlases=atlases, extras=extras,
                    compression=dict(lossless=False, quality=95, material='WebP', native_reference='lossless PNG'))
    (payload/'manifest.json').write_text(json.dumps(manifest, separators=(',',':'))+'\n')
    names = ['manifest.json'] + [p.name for p in descriptors]
    for atlas in atlases:
        names.extend((atlas['file'], atlas['reference_file']))
    if set(names) != {p.name for p in payload.iterdir()}:
        raise ValueError('Unexpected files in pack')
    archive = args.site / f'upscale-v{args.version}.zip'
    with zipfile.ZipFile(archive, 'x', zipfile.ZIP_DEFLATED, compresslevel=6) as bundle:
        for name in sorted(names):
            bundle.write(payload/name, name)
    catalog = dict(id='upscale', version=args.version, url=f'https://pe.polanka.ovh/pe2/{archive.name}',
                   sha256=checksum(archive), size=archive.stat().st_size, format='webp-reference-png',
                   minimum_game_version='0.3.9-hd.1401.3', required_features=['pe2-atlas-v1'], files=len(names))
    for name in ['catalog.json', f'catalog-v{args.version}.json']:
        (args.site/name).write_text(json.dumps(catalog,indent=2)+'\n')
