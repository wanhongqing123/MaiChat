"""Package a native MaiIM SDK and gate publication of one MaiChat draft on both SDKs."""
import argparse
import hashlib
import io
import json
import re
import stat
import subprocess
import tempfile
import zipfile
from pathlib import Path

SOURCE = Path(__file__).resolve().parent
ROOT = SOURCE.parents[1]
VERSION_FILE = SOURCE.parent / 'VERSION'
REPO = 'wanhongqing123/MaiChat'
TARGETS = {'darwin-arm64': 'lib/libMaiIM.a', 'win32-x64': 'lib/MaiIM.lib'}
COMMON = {'include/MaiIM.h': SOURCE / 'MaiIM.h', 'LICENSE.MaiChat': ROOT / 'LICENSE',
          'LICENSE.nlohmann-json': SOURCE / 'LICENSE.nlohmann-json'}
# The MSVC native archive includes the transport and its static dependencies.
# Keep the original download budget separate from the unpacked inventory.
MAX_BYTES = 64 * 1024 * 1024
MAX_EXPANDED_BYTES = 256 * 1024 * 1024
VENDOR = ROOT / 'MaiAgent/third_party'
SESSION_LICENSES = ('openssl/LICENSE.txt', 'curl/COPYING', 'websocketpp/COPYING',
                    'asio/asio/COPYING', 'asio/asio/LICENSE_1_0.txt')
SYSTEM_LINKS = {
    'darwin-arm64': ['CoreFoundation', 'SystemConfiguration'],
    'win32-x64': ['ws2_32', 'crypt32', 'advapi32', 'user32', 'bcrypt', 'iphlpapi', 'normaliz', 'winmm'],
}
# Both platforms must define these symbols in their archive index. A mere
# undefined reference in an object file does not satisfy a consumer link.
REQUIRED_SYMBOLS = (b'maiim_create', b'maiimSessionCreate', b'maiimSessionStart', b'maiimSessionRequest',
                    b'maiimSessionDestroy', b'OSSL_QUIC_client_method', b'SSL_new_stream',
                    b'curl_easy_perform', b'sqlite3_open_v2')


def public_header():
    """Expand the SDK and the portable public contracts once, for the five-file binary distribution."""
    seen = set()

    roots = (SOURCE, SOURCE.parent / 'IM')

    def expand(path):
        path = path.resolve()
        if path.parent not in roots or path.suffix != '.h':
            raise ValueError('unexpected SDK header')
        if path in seen:
            return ''
        seen.add(path)
        code = path.read_text(encoding='utf-8').replace('#pragma once\n', '')
        return re.sub(r'^#include "([^"]+)"$', lambda m: expand(path.parent / m[1]), code, flags=re.M)

    return ('#pragma once\n' + expand(SOURCE / 'MaiIM.h')).encode('utf-8')


def common_bytes(name):
    if name == 'include/MaiIM.h':
        return public_header()
    data = COMMON[name].read_bytes()
    if name == 'LICENSE.MaiChat':
        # Keep the five-file layout consumed by MaiStudio. The following
        # notices apply to their respective bundled components only.
        for relative in SESSION_LICENSES:
            data += ('\n\n--- ' + relative + ' ---\n').encode() + (VENDOR / relative).read_text(encoding='utf-8').encode('utf-8')
        data += b'\n\n--- SQLite ---\nSQLite is in the public domain. https://sqlite.org/copyright.html\n'
    return data


def require(ok, reason):
    if not ok:
        raise ValueError(reason)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def host_version():
    # Same X.Y.Z grammar as MaiChatVersion.cmake. Do not silently accept a
    # missing file, an extra line or a version normalized by CMake.
    value = re.sub(r'\r?\n\Z', '', VERSION_FILE.read_bytes().decode('ascii'))
    require(re.fullmatch(r'(?:0|[1-9][0-9]*)(?:[.](?:0|[1-9][0-9]*)){2}', value),
            'expected one X.Y.Z version in MaiChat/VERSION')
    return value


def names(tag, target):
    require(re.fullmatch(r'v\d+\.\d+\.\d+(?:-[A-Za-z0-9]+(?:[.-][A-Za-z0-9]+)*)?', tag),
            'expected vX.Y.Z or vX.Y.Z-prerelease')
    require(tag[1:].split('-', 1)[0] == host_version(), 'tag must match MaiChat/VERSION')
    archive = f'MaiIM-SDK-{tag[1:]}-{target}.zip'
    return archive, archive + '.sha256'


def directory(tag):
    names(tag, 'darwin-arm64')
    return ROOT / '.cache' / 'maiim-sdk' / 'releases' / tag


def revision():
    # Bind the library to the checkout actually built, even before creating a tag.
    subprocess.run(['git', 'diff', '--quiet', 'HEAD', '--', 'MaiChat/IM', 'MaiChat/MaiIM', 'MaiChat/VERSION',
                    'MaiChat/MaiChatVersion.cmake', 'LICENSE',
                    'MaiChat/SessionIM/MaiSessionEvents.h', 'MaiChat/Conversation/MaiRemoteEvent.h',
                    'MaiAgent/scripts/build-openssl-windows.ps1', 'MaiAgent/third_party/nlohmann/json.hpp',
                    *('MaiAgent/third_party/' + name for name in ('asio','websocketpp','sqlite','curl','openssl'))],
                   cwd=ROOT, check=True)
    return subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=ROOT, text=True).strip()


def check_library(data, target):
    # Both static library formats use ar. Skip linker indices and BSD extended names.
    require(data.startswith(b'!<arch>\n'), 'invalid static archive')
    pos = 8
    objects = 0
    missing = set(REQUIRED_SYMBOLS)
    while pos < len(data):
        header = data[pos:pos + 60]
        require(header[58:] == b'`\n', 'invalid archive member')
        length = int(header[48:58])
        pos += 60
        require(0 < length <= len(data) - pos, 'invalid member length')
        name = header[:16].strip()
        member = data[pos:pos + length]
        pos += length + length % 2
        if name.startswith(b'#1/'):
            size = int(name[3:])
            name, member = member[:size], member[size:]
        if name == b'/' or name.startswith(b'__.SYMDEF'):
            prefix = b'_' if target == 'darwin-arm64' else b''
            missing = {s for s in missing if prefix + s + b'\0' not in member}
            continue
        if name == b'//':
            continue
        if target == 'darwin-arm64':
            valid = member[:8] == bytes.fromhex('cffaedfe0c000001') and member[12:16] == b'\1\0\0\0'
        else:
            # COFF Machine, also at offset 6 for MSVC /bigobj.
            machine = member[6:8] if member.startswith(b'\0\0\xff\xff') else member[:2]
            valid = len(member) > 20 and machine == b'\x64\x86'
        require(valid, 'wrong object architecture for ' + target)
        objects += 1
    require(objects > 0, 'missing MaiIM object code')
    require(not missing, 'incomplete native Session SDK: ' + ', '.join(s.decode() for s in sorted(missing)))


def sdk_manifest(target, files):
    system, arch = target.split('-')
    return dict(name='MaiIM', version=host_version(), abi=1, target=target, platform=system,
                arch=arch, header='include/MaiIM.h', library=TARGETS[target],
                session_transports=['quic', 'tls', 'wss'], session_system_links=SYSTEM_LINKS[target],
                source_sha256=sha((SOURCE / 'MaiIM.cpp').read_bytes()),
                sha256={key: sha(value) for key, value in files.items()})


def verify(tag, target, commit, data, checksum):
    archive, _ = names(tag, target)
    require(len(data) <= MAX_BYTES, 'oversized SDK download')
    require(checksum == f'{sha(data)}  {archive}\n'.encode(), 'bad checksum for ' + archive)
    library = TARGETS[target]
    expected = set(COMMON) | {library, 'manifest.json'}
    with zipfile.ZipFile(io.BytesIO(data)) as package:
        require(sorted(package.namelist()) == sorted(expected), 'unexpected or duplicate ZIP entry')
        require(sum(info.file_size for info in package.infolist()) <= MAX_EXPANDED_BYTES, 'oversized SDK')
        for info in package.infolist():
            require(stat.S_IFMT(info.external_attr >> 16) in (0, stat.S_IFREG), 'non-file ZIP entry')
        files = {name: package.read(name) for name in expected}
    manifest = json.loads(files.pop('manifest.json'))
    metadata = dict(sdk_manifest(target, files), release_tag=tag, commit=commit)
    require(manifest == metadata, 'manifest mismatch for ' + archive)
    for name in COMMON:
        require(files[name] == common_bytes(name), 'wrong SDK input ' + name)
    check_library(files[library], target)


def package_sdk(dist, tag, target, commit):
    """Stage only the four audited files and a release-specific copy of the manifest."""
    archive, sidecar = names(tag, target)
    manifest = json.loads((dist / 'manifest.json').read_bytes())
    manifest.update(release_tag=tag, commit=commit)
    output = directory(tag)
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output) as tmp:
        path = Path(tmp) / archive
        with zipfile.ZipFile(path, 'w', zipfile.ZIP_DEFLATED) as package:
            for name in [*COMMON, TARGETS[target]]:
                package.writestr(name, (dist / name).read_bytes())
            package.writestr('manifest.json', json.dumps(manifest, indent=2) + '\n')
        data = path.read_bytes()
        checksum = f'{sha(data)}  {archive}\n'.encode()
        verify(tag, target, commit, data, checksum)
        (Path(tmp) / sidecar).write_bytes(checksum)
        for name in (archive, sidecar):
            (Path(tmp) / name).replace(output / name)
            print(output / name)


def api(path, *args, payload=None):
    cmd = ['gh', 'api', '--hostname', 'github.com', f'repos/{REPO}/{path}', *args]
    if payload is not None:
        cmd += ['--method', 'PATCH', '--input', '-']
    return subprocess.check_output(cmd, input=json.dumps(payload).encode() if payload else None)


def draft(rid, tag, commit):
    # Resolve annotated as well as lightweight tags. Never auto-create or move a tag.
    ref = json.loads(api('git/ref/tags/' + tag))['object']
    if ref['type'] == 'tag':
        ref = json.loads(api('git/tags/' + ref['sha']))['object']
    require(ref['type'] == 'commit' and ref['sha'] == commit, 'remote tag differs from HEAD')
    item = json.loads(api(f'releases/{rid}'))
    require(item['id'] == rid and item['draft'] is True and item['tag_name'] == tag,
            'expected matching draft ID and tag')
    return item


def notes(tag):
    lines = ['## MaiChat IM SDK（MaiIM）', '',
             '按平台下载静态库和同名校验文件，放在同一目录后执行下列命令。校验通过后解压，使用包内头文件和静态库。', '']
    for target in TARGETS:
        archive, sidecar = names(tag, target)
        url = f'https://github.com/{REPO}/releases/download/{tag}/'
        lines.append(f'- [{archive}]({url}{archive}) · [SHA-256]({url}{sidecar}) · `shasum -a 256 -c {sidecar}`')
    return '\n'.join(lines)


def publish(rid, tag, commit, prerelease, latest):
    item = draft(rid, tag, commit)
    assets = {a['name']: a for a in item['assets']}
    required = {n for t in TARGETS for n in names(tag, t)}
    require(len(assets) == len(item['assets']) and
            {n for n in assets if n.startswith('MaiIM-SDK-')} == required, 'wrong set of SDK assets')
    require(all(a['state'] == 'uploaded' and a['size'] > 0 for a in assets.values()),
            'unfinished draft upload')
    require(assets.keys() - required, 'missing MaiChat release assets')

    def download(name):
        asset = assets[name]
        require(asset['size'] <= (512 if name.endswith('.sha256') else MAX_BYTES), 'asset too large')
        data = api(f"releases/assets/{asset['id']}", '-H', 'Accept: application/octet-stream')
        require(len(data) == asset['size'] and asset['digest'] == 'sha256:' + sha(data),
                'GitHub digest or size mismatch for ' + name)
        return data

    for target in TARGETS:
        verify(tag, target, commit, *(download(name) for name in names(tag, target)))
    # Recheck edited notes, tag and asset IDs after downloading. Only one write publishes.
    current = draft(rid, tag, commit)
    require(current['body'] == item['body'] and current['updated_at'] == item['updated_at'] and
            [(a['id'], a['name'], a['digest'], a['state']) for a in current['assets']] ==
            [(a['id'], a['name'], a['digest'], a['state']) for a in item['assets']],
            'draft changed during verification')
    body = (item['body'] or '').rstrip() + '\n\n' + notes(tag)
    response = json.loads(api(f'releases/{rid}', payload=dict(body=body, draft=False,
                              prerelease=prerelease, make_latest='true' if latest else 'false')))
    require(response['id'] == rid and response['draft'] is False, 'publication not confirmed')
    print(response['html_url'])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    actions = parser.add_subparsers(dest='action', required=True)
    for action in ['verify', 'upload', 'publish']:
        cmd = actions.add_parser(action)
        cmd.add_argument('--tag', required=True)
        if action != 'verify':
            cmd.add_argument('--id', required=True, type=int)
        if action == 'upload':
            cmd.add_argument('--target', choices=TARGETS, required=True)
        if action == 'publish':
            mode = cmd.add_mutually_exclusive_group(required=True)
            for flag in ['--latest', '--no-latest', '--prerelease']:
                mode.add_argument(flag, action='store_true')
    args = parser.parse_args()
    path = directory(args.tag)
    commit = revision()
    if args.action == 'publish':
        publish(args.id, args.tag, commit, args.prerelease, args.latest)
        return
    for target in ([args.target] if args.action == 'upload' else TARGETS):
        paths = [path / name for name in names(args.tag, target)]
        verify(args.tag, target, commit, *(p.read_bytes() for p in paths))
        print('verified', target)
        if args.action == 'upload':
            draft(args.id, args.tag, commit)
            subprocess.run(['gh', 'release', 'upload', args.tag, '--repo', 'github.com/' + REPO,
                            *paths], check=True)


if __name__ == '__main__':
    main()
