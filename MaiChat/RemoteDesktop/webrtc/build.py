"""Build WebRTC from the project's gitlink. Run 'verify' on every consuming host."""
import argparse
import hashlib
import json
import os
import platform
import plistlib
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
MODULE = ROOT / 'WebRTC'
CACHE = ROOT / '.cache' / 'webrtc'
REVISION = HERE / 'REVISION'
REMOTE = 'https://webrtc.googlesource.com/src.git'
PEER = ROOT / 'MaiChat' / 'desktop' / 'src' / 'remote'
HOSTS = {'windows': 'Windows', 'android': 'Linux', 'ios': 'Darwin', 'macos': 'Darwin'}
ABIS = {'arm64-v8a': 183, 'armeabi-v7a': 40}
MANIFEST = 'source.json'


def git(directory, *args):
    return subprocess.check_output(['git', '-c', 'submodule.recurse=false', *args],
                                   cwd=directory, text=True).strip()


def revision():
    # Archive builds can read REVISION without the parent .git directory.
    pin = REVISION.read_text('ascii').strip()
    if not re.fullmatch('[0-9a-f]{40}', pin):
        raise ValueError('Invalid WebRTC revision')
    if (ROOT / '.git').exists():
        entry = git(ROOT, 'ls-files', '--stage', '--', 'WebRTC')
        if entry != f'160000 {pin} 0\tWebRTC':
            raise ValueError('WebRTC gitlink differs from REVISION. Stage both together.')
    return pin


def require_checkout(pin):
    if not (MODULE / '.git').exists() or git(MODULE, 'rev-parse', 'HEAD') != pin:
        raise ValueError('Run git submodule update --init --depth 1 -- WebRTC')
    if git(MODULE, 'status', '--porcelain', '--untracked-files=no'):
        raise ValueError('WebRTC must be clean. Apply local changes in the build recipe.')


def digest(path):
    h = hashlib.sha256()
    with path.open('rb') as stream:
        for block in iter(lambda: stream.read(1048576), b''):
            h.update(block)
    return h.hexdigest()


def recipe(target):
    # Normalize checkouts made with different core.autocrlf settings.
    sources = [Path(__file__)]
    if target == 'android':
        sources.append(HERE / 'android_bindings.py')
    if target == 'windows':
        sources += [HERE / 'peer.gn', PEER / 'WindowsPeer.cpp', PEER / 'WindowsPeer.h']
    if target == 'ios':
        sources.append(HERE.parent / 'WebRTC.podspec')
    return hashlib.sha256(b'\0'.join(p.read_bytes().replace(b'\r\n', b'\n') for p in sources)).hexdigest()


def validate(folder, target):
    def required(name):
        path = folder / name
        if not path.is_file() or not path.stat().st_size:
            raise ValueError(f'Missing or empty WebRTC output: {path}')
        return path

    required('LICENSE.md')
    if target == 'android':
        with zipfile.ZipFile(required('libwebrtc.aar')) as aar:
            if 'AndroidManifest.xml' not in aar.namelist():
                raise ValueError('Missing Android manifest')
            import android_bindings
            android_bindings.check_classes(aar.read('classes.jar'))
            libs = {name for name in aar.namelist() if name.startswith('jni/') and name.endswith('.so')}
            if libs != {f'jni/{abi}/libjingle_peerconnection_so.so' for abi in ABIS}:
                raise ValueError('Expected exactly ARMv7 and ARM64 WebRTC JNI')
            for abi, machine in ABIS.items():
                with aar.open(f'jni/{abi}/libjingle_peerconnection_so.so') as lib:
                    header = lib.read(20)
                    if header[:4] != b'\x7fELF' or int.from_bytes(header[18:20], 'little') != machine:
                        raise ValueError('Incorrect ELF architecture: ' + abi)
    elif target == 'windows':
        required('maichat_webrtc.lib')
        with required('maichat_webrtc.dll').open('rb') as dll:
            dll.seek(60)
            dll.seek(int.from_bytes(dll.read(4), 'little'))
            if dll.read(6) != b'PE\0\0\x64\x86':
                raise ValueError('Expected a Windows x64 DLL')
    elif target == 'ios':
        required('WebRTC.podspec')
        info = plistlib.loads(required('WebRTC.xcframework/Info.plist').read_bytes())
        slices = {}
        for lib in info['AvailableLibraries']:
            if lib['SupportedPlatform'] != 'ios':
                continue
            slices[lib.get('SupportedPlatformVariant', 'device')] = set(lib['SupportedArchitectures'])
            required('WebRTC.xcframework/' + lib['LibraryIdentifier'] + '/WebRTC.framework/WebRTC')
        if slices != {'device': {'arm64'}, 'simulator': {'arm64', 'x86_64'}}:
            raise ValueError('Incomplete iOS device or simulator slices')
    elif target == 'macos':
        required('WebRTC.framework/WebRTC')
        required('WebRTC.framework/Headers/WebRTC.h')
    else:
        raise ValueError('Unknown WebRTC target')


def record(folder, target, pin):
    validate(folder, target)
    files = {p.relative_to(folder).as_posix(): digest(p) for p in sorted(folder.rglob('*'))
             if p.is_file() and p != folder / MANIFEST and p.name != '.DS_Store'}
    return dict(schema=1, platform=target, revision=pin, recipe=recipe(target), files=files)


def seal(folder, target, pin):
    info = record(folder, target, pin)
    (folder / MANIFEST).write_text(json.dumps(info, indent=2, sort_keys=True) + '\n', 'utf8')


def verify(folder, target, pin):
    path = folder / MANIFEST
    try:
        matches = path.is_file() and json.loads(path.read_text('utf8')) == record(folder, target, pin)
    except (zipfile.BadZipFile, KeyError, ValueError):
        matches = False
    if not matches:
        raise ValueError(f'Missing, modified or stale SDK at {folder}. '
                         f'Build on {HOSTS[target]}: python3 MaiChat/RemoteDesktop/webrtc/build.py build {target}')


def run(directory, *args):
    print('+', *map(str, args), flush=True)
    subprocess.run([str(arg) for arg in args], cwd=directory, check=True)


def sync(work, target, pin):
    # Work in an independent, disposable clone. gclient writes nested checkouts
    # and GN needs a peer target, neither of which belongs in the submodule.
    require_checkout(pin)
    work.mkdir(parents=True, exist_ok=True)
    src = work / 'src'
    if src.resolve() == MODULE.resolve() or MODULE.resolve() in work.resolve().parents:
        raise ValueError('The build workspace must be outside the submodule')
    if (work / '.gclient').exists() and not (src / '.git').exists():
        raise ValueError('Existing .gclient in a non-WebRTC workspace')
    new_checkout = not src.exists()
    if new_checkout:
        run(work, 'git', '-c', 'core.autocrlf=false', 'clone', '--no-checkout',
            '--no-hardlinks', MODULE, 'src')
        git(src, 'remote', 'set-url', 'origin', REMOTE)
    if not (src / '.git').is_dir() or git(src, 'remote', 'get-url', 'origin') != REMOTE:
        raise ValueError('Not a standalone WebRTC workspace')
    if new_checkout or git(src, 'rev-parse', '--verify', 'HEAD') != pin:
        if (src / 'DEPS').exists() and git(src, 'status', '--porcelain', '--untracked-files=no'):
            raise ValueError('Refusing to update a modified build checkout')
        run(src, 'git', 'fetch', '--no-tags', '--depth=1', MODULE.as_uri(), pin)
        run(src, 'git', '-c', 'core.autocrlf=false', 'checkout', '--detach', pin)
    if git(src, 'status', '--porcelain', '--untracked-files=no'):
        raise ValueError('Build checkout has tracked changes')
    config = "solutions = [{'name':'src','url':'%s','deps_file':'DEPS','managed':False,'custom_deps':{}}]\n" % REMOTE
    if target in ('ios', 'android'):
        config += "target_os = ['%s']\n" % target
    (work / '.gclient').write_text(config, 'ascii')
    # Chromium's LiteRT mirror contains unused prebuilt LFS pointers. The
    # mirror has no LFS batch endpoint. Keep these out of source builds.
    os.environ['GIT_LFS_SKIP_SMUDGE'] = '1'
    os.environ['DEPOT_TOOLS_UPDATE'] = '0'
    os.environ['DEPOT_TOOLS_WIN_TOOLCHAIN'] = '0'
    tool = shutil.which('gclient.bat' if os.name == 'nt' else 'gclient')
    if not tool:
        raise ValueError('Add depot_tools to PATH before building WebRTC')
    # The system depot_tools only bootstraps the checkout. Versioned hooks
    # (especially vpython and gsutil) must use the revision in this DEPS.
    run(work, tool, 'sync', '--no-history', '--nohooks', '--jobs', '6')
    depot = src / 'third_party' / 'depot_tools'
    if not (depot / '.git').exists():
        raise ValueError('DEPS did not provide depot_tools')
    os.environ['PATH'] = str(depot) + os.pathsep + os.environ['PATH']
    if target == 'windows':
        # Only production Win64 hooks. The upstream resources hook downloads
        # audio/video fixtures for rtc_include_tests, which is disabled here.
        run(work, sys.executable, 'src/build/landmines.py', '--landmine-scripts',
            'src/tools_webrtc/get_landmines.py', '--src-dir', 'src')
        run(work, sys.executable, 'src/build/vs_toolchain.py', 'update', '--force')
        run(work, sys.executable, 'src/build/util/lastchange.py', '-o', 'src/build/util/LASTCHANGE')
        run(work, sys.executable, depot / 'download_from_google_storage.py', '--no_resume',
            '--bucket', 'chromium-browser-clang/rc', '-s', 'src/build/toolchain/win/rc/win/rc.exe.sha1')
        run(work, sys.executable, 'src/build/config/siso/configure_siso.py',
            '--rbe_instance', 'projects/rbe-webrtc-developer/instances/default_instance')
    else:
        run(work, depot / Path(tool).name, 'runhooks')
    if git(src, 'rev-parse', 'HEAD') != pin or git(src, 'status', '--porcelain', '--untracked-files=no'):
        raise ValueError('gclient changed the pinned WebRTC tree')
    return src


def gn(src, out, target, cpu, jobs):
    args = ['is_debug=false', 'is_component_build=false', 'rtc_include_tests=false',
            'rtc_build_examples=false', 'rtc_build_tools=false', 'use_remoteexec=false',
            'use_siso=true', 'symbol_level=0', 'treat_warnings_as_errors=false',
            f'target_cpu="{cpu}"']
    if target == 'sdk:mac_framework_objc':
        args += ['target_os="mac"', 'rtc_enable_objc_symbol_export=true']
    # Use the checked out launcher as the upstream Android/iOS tools do.
    # A DEPS checkout need not contain depot_tools' standalone python-bin.
    gn_tool = src / 'third_party/depot_tools/gn.py'
    out.mkdir(parents=True, exist_ok=True)
    (out / 'args.gn').write_text('\n'.join(args) + '\n', 'ascii')
    run(src, sys.executable, gn_tool, 'gen', out, '--fail-on-unused-args')
    siso = src / 'third_party/siso/cipd' / ('siso.exe' if os.name == 'nt' else 'siso')
    run(src, siso, 'ninja', '-offline', '-C', out, '-local_jobs', jobs, target)


def licenses(src, stage, target, *dirs):
    run(src, sys.executable, 'tools_webrtc/libs/generate_licenses.py',
        '--target', target, stage, *dirs)


def windows(src, stage, jobs):
    # The upstream complete_static_lib is visible only to the root and its
    # link test. Grant one extra consumer in the isolated build clone only.
    build_file = src / 'BUILD.gn'
    original = build_file.read_bytes()
    anchor = b'"//:webrtc_lib_link_test",'
    if original.count(anchor) != 1:
        raise ValueError('Upstream WebRTC target visibility changed. Review peer.gn.')
    peer = src / 'maichat_peer'
    peer.mkdir(exist_ok=True)
    for name in ['WindowsPeer.cpp', 'WindowsPeer.h']:
        shutil.copyfile(PEER / name, peer / name)
    updated = original.replace(anchor, anchor + b'\n      "//:maichat_webrtc",')
    updated += b'\n' + (HERE / 'peer.gn').read_bytes()
    out = src / 'out' / 'maichat-win-x64'
    try:
        build_file.write_bytes(updated)
        gn(src, out, 'maichat_webrtc', 'x64', jobs)
        licenses(src, stage, '//:maichat_webrtc', out)
        shutil.copyfile(out / 'maichat_webrtc.dll', stage / 'maichat_webrtc.dll')
        shutil.copyfile(out / 'maichat_webrtc.dll.lib', stage / 'maichat_webrtc.lib')
    finally:
        if build_file.read_bytes() == updated:
            build_file.write_bytes(original)


def macos(src, stage, jobs):
    dirs = []
    for cpu in ['arm64', 'x64']:
        out = src / 'out' / ('maichat-mac-' + cpu)
        gn(src, out, 'sdk:mac_framework_objc', cpu, jobs)
        dirs.append(out)
    framework = stage / 'WebRTC.framework'
    shutil.copytree(dirs[0] / 'WebRTC.framework', framework, symlinks=True)
    binary = (framework / 'WebRTC').resolve()
    if framework.resolve() not in binary.parents:
        raise ValueError('Unexpected macOS framework symlink')
    slices = [p / 'WebRTC.framework/WebRTC' for p in dirs]
    run(src, 'xcrun', 'lipo', '-create', *slices, '-output', binary)
    run(src, 'xcrun', 'lipo', '-verify_arch', 'arm64', 'x86_64', binary)
    licenses(src, stage, '//sdk:mac_framework_objc', *dirs)


def build(target, pin, work, folder, jobs):
    if platform.system() != HOSTS[target]:
        raise ValueError(f'{target} requires a {HOSTS[target]} build host')
    src = sync(work, target, pin)
    folder.parent.mkdir(parents=True, exist_ok=True)
    # Publish only complete outputs. Never delete an arbitrary user directory.
    if folder.is_symlink() or (folder.exists() and not (folder / MANIFEST).is_file()):
        raise ValueError(f'Not a WebRTC output directory: {folder}')
    with tempfile.TemporaryDirectory(prefix='rtc-', dir=folder.parent) as temp:
        stage = Path(temp) / target
        stage.mkdir()
        if target == 'android':
            run(src, sys.executable, 'tools_webrtc/android/build_aar.py',
                '--build-dir', src / 'out_maichat_aar', '--output', stage / 'libwebrtc.aar',
                '--arch', *ABIS, '--extra-ninja-switches=-local_jobs=' + str(jobs))
            import android_bindings
            android_bindings.repack(src, stage / 'libwebrtc.aar')
        elif target == 'ios':
            out = src / 'out_maichat_ios'
            run(src, sys.executable, 'tools_webrtc/ios/build_ios_libs.py',
                '--output-dir', out, '--deployment-target', '16.0',
                '--arch', 'device:arm64', 'simulator:arm64', 'simulator:x64')
            shutil.copytree(out / 'WebRTC.xcframework', stage / 'WebRTC.xcframework', symlinks=True)
            shutil.copyfile(stage / 'WebRTC.xcframework/LICENSE.md', stage / 'LICENSE.md')
            shutil.copyfile(HERE.parent / 'WebRTC.podspec', stage / 'WebRTC.podspec')
        elif target == 'macos':
            macos(src, stage, jobs)
        else:
            windows(src, stage, jobs)
        if pin != revision() or git(src, 'rev-parse', 'HEAD') != pin:
            raise ValueError('WebRTC revision changed during build')
        seal(stage, target, pin)
        old = Path(temp) / 'previous'
        if folder.exists():
            folder.rename(old)
        try:
            stage.rename(folder)
        except OSError:
            if old.exists():
                old.rename(folder)
            raise


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=['build', 'verify', 'pin', 'check'])
    parser.add_argument('target', choices=HOSTS, nargs='?')
    parser.add_argument('--work', type=Path, default=ROOT / '.cache/webrtc-source')
    parser.add_argument('--jobs', type=int, default=8)
    args = parser.parse_args()
    if args.action == 'pin':
        pin = git(MODULE, 'rev-parse', 'HEAD')
        require_checkout(pin)
        REVISION.write_bytes((pin + '\n').encode('ascii'))
        print('Stage WebRTC and', REVISION)
        return
    pin = revision()
    if args.action == 'check':
        require_checkout(pin)
        print('WebRTC', pin)
        return
    if not args.target or args.jobs < 1:
        parser.error('Please provide a target and a positive job count')
    folder = CACHE / args.target
    if args.action == 'build':
        build(args.target, pin, args.work.resolve(), folder, args.jobs)
    verify(folder, args.target, pin)
    print('WebRTC', args.target, pin, folder)


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError, zipfile.BadZipFile, subprocess.CalledProcessError) as exc:
        sys.exit('WebRTC: ' + str(exc))
