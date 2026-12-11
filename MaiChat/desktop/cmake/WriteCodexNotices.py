#!/usr/bin/env python3
"""Collect retained Codex/crate notices without copying dependency source trees."""
import argparse
import hashlib
import json
from pathlib import Path


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    root = args.source.resolve()
    inventory = json.loads((root / 'MAI_CRATES.json').read_text(encoding='utf-8'))
    parts = ['MaiChat embedded Codex: retained upstream and dependency notices.\n']
    for filename in ('LICENSE', 'NOTICE'):
        parts += [f'\n===== Codex / {filename} =====\n',
                  (root / filename).read_text(encoding='utf-8', errors='replace')]
    for package in inventory['packages']:
        directory = root / 'codex-rs/rust-vendor' / package['directory']
        if not directory.is_dir():
            raise SystemExit('Missing pinned package directory: ' + package['directory'])
        parts.append(f"\n===== {package['name']} {package['version']} ({package['license']}) =====\n")
        notices = set()
        for path in directory.rglob('*'):
            # Only ordinary retained notice files; no symlink traversal or source
            # contents. Cargo's explicit license-file is included separately.
            name = path.name.casefold()
            if not path.is_symlink() and path.is_file() and (
                    name.startswith(('license', 'licence', 'copying', 'notice', 'copyright'))):
                notices.add(path)
        declared = package.get('licenseFile')
        if declared:
            path = (directory / declared).resolve()
            if not path.is_relative_to(directory.resolve()) or not path.is_file():
                raise SystemExit('Invalid declared license-file: ' + package['directory'])
            notices.add(path)
        for path in sorted(notices):
            data = path.read_bytes()
            parts += [f"\n--- {path.relative_to(directory)} SHA256 {hashlib.sha256(data).hexdigest()} ---\n",
                      data.decode('utf-8', errors='replace')]
        if not notices:
            parts.append('No separate notice file is shipped in the pinned crate; see declared SPDX license above.\n')
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(''.join(parts), encoding='utf-8')
    print(json.dumps({'packages': len(inventory['packages']), 'bytes': args.output.stat().st_size}))


if __name__ == '__main__':
    main()
