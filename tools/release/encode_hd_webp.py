"""Encode PE2 runtime atlases using the two-plane format and encoder settings from PE1."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import shutil
import subprocess
import tempfile

from PIL import Image


def encode(source, destination):
    if source.suffix in {'.pe2fg', '.pe2bg'}:
        shutil.copyfile(source, destination/source.name)
        return
    if source.suffix != '.png':
        return
    with Image.open(source) as image:
        if image.width != 1088 or image.height % 136:
            raise ValueError(f'Invalid atlas dimensions: {source}')
        height = image.height // 2
        reference = image.crop((0, height, image.width, image.height))
        reference.save(destination/(source.stem + '.ref.png'))
        with tempfile.TemporaryDirectory(dir=destination) as work:
            material = Path(work)/'material.png'
            image.crop((0, 0, image.width, height)).save(material, compress_level=1)
            subprocess.run(['cwebp', '-quiet', '-q', '95', '-m', '6', '-exact',
                            str(material), '-o', str(destination/source.with_suffix('.webp').name)], check=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.parent.mkdir(parents=True, exist_ok=True)
    if args.output.exists():
        parser.error('Output directory already exists')
    with tempfile.TemporaryDirectory(dir=args.output.parent) as temp:
        staging = Path(temp)/'payload'
        staging.mkdir()
        with ThreadPoolExecutor(max_workers=10) as pool:
            for _ in pool.map(lambda path: encode(path, staging), sorted(args.source.iterdir())):
                pass
        staging.rename(args.output)
