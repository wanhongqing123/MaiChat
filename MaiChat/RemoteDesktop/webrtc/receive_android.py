"""Import a verified WebRTC AAR from an explicitly selected main workflow run."""
import argparse
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

import build

REPO = 'wanhongqing123/MaiChat'
WORKFLOW = '.github/workflows/webrtc-android.yml'
FILES = {'libwebrtc.aar', 'LICENSE.md', build.MANIFEST}


def install(source, dest, pin):
    # Never disturb a working cache until the new files have all been checked.
    build.verify(source, 'android', pin)
    if {p.name for p in source.iterdir()} != FILES or any(p.is_symlink() for p in source.iterdir()):
        raise ValueError('Unexpected files in the WebRTC artifact')
    if dest.is_symlink() or (dest.exists() and {p.name for p in dest.iterdir()} != FILES):
        raise ValueError('Destination is not a managed Android SDK directory')
    with tempfile.TemporaryDirectory(dir=dest.parent, prefix='import-') as tmp:
        staged, previous = Path(tmp) / 'new', Path(tmp) / 'previous'
        shutil.copytree(source, staged)
        build.verify(staged, 'android', pin)
        if dest.exists():
            dest.rename(previous)
        try:
            staged.rename(dest)
        except OSError:
            if previous.exists():
                previous.rename(dest)
            raise


def artifact_name(run):
    if (run.get('event') != 'workflow_dispatch' or run.get('head_branch') != 'main'
            or run.get('conclusion') != 'success' or run.get('path') != WORKFLOW
            or run.get('head_repository', {}).get('full_name') != REPO
            or not re.fullmatch('[a-f0-9]{40}', run.get('head_sha', ''))):
        raise ValueError('Expected a successful main WebRTC workflow run in ' + REPO)
    return 'webrtc-android-' + run['head_sha']


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('run_id', type=int)
    args = parser.parse_args()
    pin = build.revision()
    run = json.loads(subprocess.check_output(
        ['gh', 'api', f'repos/{REPO}/actions/runs/{args.run_id}']))
    name = artifact_name(run)
    build.CACHE.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=build.CACHE) as temporary:
        subprocess.run(['gh', 'run', 'download', str(args.run_id), '--repo', REPO, '--name', name,
                        '--dir', temporary], check=True)
        install(Path(temporary), build.CACHE / 'android', pin)
    print('WebRTC Android verified:', pin)


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, subprocess.CalledProcessError) as exc:
        sys.exit('WebRTC: ' + str(exc))
