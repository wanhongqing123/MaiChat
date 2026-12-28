"""Build, exercise and stage a self-contained native SDK for local consumers."""
import argparse
import json
import platform
import subprocess
from pathlib import Path

from release import COMMON, TARGETS, check_library, directory, host_version, package_sdk, revision, sdk_manifest

source = Path(__file__).resolve().parent
root = source.parents[1]


def run(*args):
    subprocess.run(list(map(str, args)), check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--target', choices=TARGETS, required=True)
    parser.add_argument('--tag', help='also generate the two assets for this MaiChat release')
    args = parser.parse_args()
    if args.tag:
        directory(args.tag)
        commit = revision()
    version = host_version()
    mac = args.target == 'darwin-arm64'
    if platform.system() != ('Darwin' if mac else 'Windows'):
        parser.error('Run on the target OS to validate the resulting library.')
    work = root / '.cache' / 'maiim-sdk'
    build = work / 'build' / args.target
    dist = work / args.target
    flags = ['-DCMAKE_OSX_ARCHITECTURES=arm64', '-DCMAKE_OSX_DEPLOYMENT_TARGET=11.0'] if mac else ['-A', 'x64']
    run('cmake', '-S', source, '-B', build, '-DCMAKE_BUILD_TYPE=Release', *flags)
    run('cmake', '--build', build, '--config', 'Release', '--parallel', '4')
    # Check the actual configured build before staging any SDK files.
    cache = (build / 'CMakeCache.txt').read_text(encoding='utf-8').splitlines()
    if f'CMAKE_PROJECT_VERSION:STATIC={version}' not in cache or host_version() != version:
        raise RuntimeError('SDK build version differs from MaiChat/VERSION')
    run('ctest', '--test-dir', build, '-C', 'Release', '--output-on-failure')
    run('cmake', '--install', build, '--config', 'Release', '--prefix', dist)
    library = TARGETS[args.target]
    if mac:
        run('lipo', '-verify_arch', 'arm64', dist / library)
    files = {name: (dist / name).read_bytes() for name in [*COMMON, library]}
    check_library(files[library], args.target)
    manifest = sdk_manifest(args.target, files)
    if manifest['version'] != version:
        raise RuntimeError('MaiChat/VERSION changed while installing the SDK')
    (dist / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n', encoding='utf-8')
    print(dist)
    if args.tag:
        if revision() != commit:
            raise RuntimeError('source revision changed during build')
        package_sdk(dist, args.tag, args.target, commit)


if __name__ == '__main__':
    main()
