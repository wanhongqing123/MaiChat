"""Build, exercise and stage a self-contained native SDK for local consumers."""
import argparse
import hashlib
import json
import platform
import subprocess
from pathlib import Path

source = Path(__file__).resolve().parent
root = source.parents[1]


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def run(*args):
    subprocess.run(list(map(str, args)), check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--target', choices=['darwin-arm64', 'win32-x64'], required=True)
    args = parser.parse_args()
    system, arch = args.target.split('-')
    mac = system == 'darwin'
    if platform.system() != ('Darwin' if mac else 'Windows'):
        parser.error('Run on the target OS to validate the resulting library.')
    work = root / '.cache' / 'maiim-sdk'
    build = work / 'build' / args.target
    dist = work / args.target
    flags = ['-DCMAKE_OSX_ARCHITECTURES=arm64', '-DCMAKE_OSX_DEPLOYMENT_TARGET=11.0'] if mac else ['-A', 'x64']
    run('cmake', '-S', source, '-B', build, '-DCMAKE_BUILD_TYPE=Release', *flags)
    run('cmake', '--build', build, '--config', 'Release', '--parallel', '4')
    run('ctest', '--test-dir', build, '-C', 'Release', '--output-on-failure')
    run('cmake', '--install', build, '--config', 'Release', '--prefix', dist)
    library = 'lib/libMaiIM.a' if mac else 'lib/MaiIM.lib'
    files = ['include/MaiIM.h', library, 'LICENSE.MaiChat', 'LICENSE.nlohmann-json']
    if mac:
        run('lipo', '-verify_arch', 'arm64', dist / library)
    manifest = dict(name='MaiIM', version='1.0.0', abi=1, target=args.target,
                    platform=system, arch=arch, header=files[0], library=library,
                    source_sha256=digest(source / 'MaiIM.cpp'),
                    sha256={name: digest(dist / name) for name in files})
    (dist / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n', encoding='utf-8')
    print(dist)


if __name__ == '__main__':
    main()
