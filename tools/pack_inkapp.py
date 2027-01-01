#!/usr/bin/env python3
"""Validate INKAPP 2 sources and build an offline, reproducible SD distribution ZIP."""

import argparse
from pathlib import Path
import shutil
import tempfile
import zipfile

from check_inkapp import require, validate


def pack(programs, output):
    # Stage outside the asset trees. Do not overwrite an existing deployment.
    names = set()
    entries = []
    for program in programs:
        require(program.suffix.lower() == '.inkapp' and not program.is_symlink() and program.is_file(),
                program, 'expected a regular .inkapp file')
        require(program.stat().st_size <= 3072, program, 'exceeds foreground sourceBytes')
        source = program.read_bytes()
        try:
            validate(source.decode('utf-8'))
        except ValueError as exc:
            raise ValueError(f'{program}: {exc}') from exc
        entries.append((program.name, source))
        assets = program.with_suffix('.assets')
        require(not assets.is_symlink(), assets, 'symlink')
        if assets.exists():
            require(assets.is_dir(), assets, 'expected a directory')
            for path in assets.rglob('*'):
                require(not path.is_symlink(), path, 'symlink')
                if path.is_dir():
                    continue
                require(path.is_file() and path.stat().st_size <= 0xffffffff, path, 'invalid asset')
                entries.append((path.relative_to(program.parent).as_posix(), path))
    for name, _ in entries:
        for part in name.split('/'):
            require(part and not part.startswith(' ') and not part.endswith(('.', ' ')) and
                    not any(ord(c) < 32 or c in ':\\*?"<>|\x7f' for c in part), name, 'invalid SD name')
        require(name.casefold() not in names, name, 'duplicate SD path')
        names.add(name.casefold())
    with tempfile.TemporaryFile() as stage:
        with zipfile.ZipFile(stage, 'w') as archive:
            for name, item in sorted(entries):
                info = zipfile.ZipInfo(name)  # Fixed timestamp, no local directory or file attributes.
                info.create_system = 3
                if isinstance(item, bytes):
                    archive.writestr(info, item)  # Keep the exact installation identity, including BOM and CRLF.
                else:
                    info.file_size = item.stat().st_size
                    with item.open('rb') as src, archive.open(info, 'w') as dst:
                        shutil.copyfileobj(src, dst)
        stage.seek(0)
        with output.open('xb') as dst:
            try:
                shutil.copyfileobj(stage, dst)
                dst.flush()
            except OSError:
                dst.close()
                output.unlink()
                raise
    return len(entries)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('programs', nargs='+', type=Path)
    parser.add_argument('--out', type=Path, required=True)
    args = parser.parse_args()
    try:
        count = pack(args.programs, args.out)
    except (OSError, ValueError, RecursionError) as exc:
        parser.error(str(exc))
    print(f'{args.out}: {count} files (extract to MicroSD before running)')
