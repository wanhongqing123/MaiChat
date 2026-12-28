"""Offline publication tests. No GitHub credentials, network or native toolchain."""
import copy
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import release as sdk

TAG = 'v' + sdk.host_version() + '-local.1'
COMMIT = 'a' * 40


def ar_fixture(target):
    # Synthetic ar member for testing the cross-platform header checks only.
    header = bytes.fromhex('cffaedfe0c0000010000000001000000' if target == 'darwin-arm64'
                           else '6486') + bytes(20) + b'maiim_create'
    def member(name, data):
        return name.ljust(48) + str(len(data)).encode().ljust(10) + b'`\n' + data + b'\n' * (len(data) % 2)

    mac = target == 'darwin-arm64'
    symbols = b''.join((b'_' if mac else b'') + s + b'\0' for s in sdk.REQUIRED_SYMBOLS)
    return b'!<arch>\n' + member(b'__.SYMDEF' if mac else b'/', symbols) + member(b'test.o/', header)


class ReleaseTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        work = Path(tmp.name)
        directory = patch.object(sdk, 'directory', return_value=work)
        directory.start()
        self.addCleanup(directory.stop)
        self.assets = {}
        self.item = dict(id=123, draft=True, tag_name=TAG, body='app notes', updated_at='t',
                         assets=[dict(name='app.dmg', state='uploaded', size=8, id=1, digest='a')])
        self.writes = []
        self.reads = 0
        for target, library in sdk.TARGETS.items():
            dist = work / target
            files = {key: sdk.common_bytes(key) for key in sdk.COMMON}
            files[library] = ar_fixture(target)
            for name, data in files.items():
                (dist / name).parent.mkdir(parents=True, exist_ok=True)
                (dist / name).write_bytes(data)
            (dist / 'manifest.json').write_text(json.dumps(sdk.sdk_manifest(target, files)))
            with patch('builtins.print'):
                sdk.package_sdk(dist, TAG, target, COMMIT)
            for name in sdk.names(TAG, target):
                data = (work / name).read_bytes()
                idx = len(self.assets) + 2
                self.assets[idx] = data
                self.item['assets'].append(dict(name=name, id=idx, state='uploaded',
                                                size=len(data), digest='sha256:' + sdk.sha(data)))

    def api(self, path, *args, payload=None):
        if payload:
            self.writes.append(payload)
            self.assertEqual(path, 'releases/123')
            return json.dumps(dict(id=123, draft=False, html_url='offline'))
        if path.startswith('git/ref/'):
            return json.dumps(dict(object=dict(type='commit', sha=COMMIT)))
        if path == 'releases/123':
            self.reads += 1
            return json.dumps(self.item)
        return self.assets[int(path.split('/')[-1])]

    def publish(self, commit=COMMIT):
        with patch.object(sdk, 'api', self.api), patch('builtins.print'):
            sdk.publish(123, TAG, commit, True, False)

    def test_distributed_header_is_standalone(self):
        header = sdk.public_header()
        self.assertNotIn(b'#include "', header)
        for symbol in [b'class MessageManager final', b'struct MessageDraft', b'char* maiim_chat_create(',
                       b'class Client {', b'class SessionClient final', b'MaiIMSessionHandle* maiimSessionCreate(',
                       b'MaiIMRoute maiim_resolve_route(']:
            self.assertEqual(header.count(symbol), 1)

    def test_missing_session_implementation_or_quic_blocks_release(self):
        for target in sdk.TARGETS:
            for symbol in [b'maiimSessionCreate', b'OSSL_QUIC_client_method', b'curl_easy_perform']:
                data = ar_fixture(target).replace(symbol, b'X' * len(symbol))
                with self.assertRaisesRegex(ValueError, 'incomplete native Session SDK'):
                    sdk.check_library(data, target)

    def test_native_library_expansion_has_a_separate_bounded_budget(self):
        self.assertGreater(sdk.MAX_EXPANDED_BYTES, 127839648 + 1024 * 1024)
        self.assertEqual(sdk.MAX_BYTES, 64 * 1024 * 1024)
        with patch.object(sdk, 'MAX_EXPANDED_BYTES', 100):
            with self.assertRaisesRegex(ValueError, 'oversized SDK'):
                sdk.verify(TAG, 'darwin-arm64', COMMIT, self.assets[2], self.assets[3])
        with patch.object(sdk, 'MAX_BYTES', len(self.assets[2])-1):
            with self.assertRaisesRegex(ValueError, 'oversized SDK download'):
                sdk.verify(TAG, 'darwin-arm64', COMMIT, self.assets[2], self.assets[3])

    def test_version_is_shared_by_both_targets_and_both_tag_forms(self):
        for target in sdk.TARGETS:
            version = sdk.host_version()
            self.assertEqual(sdk.sdk_manifest(target, {})['version'], version)
            for suffix in ['', '-rc.2']:
                tag = 'v' + version + suffix
                self.assertEqual(sdk.names(tag, target)[0], f'MaiIM-SDK-{tag[1:]}-{target}.zip')
        with self.assertRaisesRegex(ValueError, 'tag must match'):
            sdk.names('v' + sdk.host_version() + '9', 'darwin-arm64')

    def test_version_change_rejects_old_tag_and_invalid_versions(self):
        with tempfile.TemporaryDirectory() as tmp:
            source = Path(tmp) / 'VERSION'
            with patch.object(sdk, 'VERSION_FILE', source):
                source.write_bytes(b'99.12.0\r\n')
                self.assertEqual(sdk.host_version(), '99.12.0')
                with self.assertRaisesRegex(ValueError, 'tag must match'):
                    sdk.names(TAG, 'win32-x64')
                for invalid in ['', '7.1', '7.1.0.0', '07.1.0', ' 7.1.0', '7.1.0 ', '7.1.0\r', '7.1.1\n7.1.2', '7.1.2\n\n']:
                    source.write_bytes(invalid.encode('ascii'))
                    with self.assertRaises(ValueError):
                        sdk.host_version()

    def test_publish_once_with_both_downloads_and_notes(self):
        self.publish()
        self.assertEqual(self.reads, 2)
        self.assertEqual(len(self.writes), 1)
        body = self.writes[0]['body']
        self.assertTrue(body.startswith('app notes'))
        self.assertTrue(self.writes[0]['prerelease'])
        self.assertEqual(self.writes[0]['make_latest'], 'false')
        for target in sdk.TARGETS:
            for name in sdk.names(TAG, target):
                self.assertIn(f'/download/{TAG}/{name}', body)

    def test_each_missing_or_corrupt_asset_blocks(self):
        original = copy.deepcopy(self.item)
        for index in range(1, 5):
            self.item['assets'].pop(index)
            with self.assertRaises(ValueError):
                self.publish()
            self.item = copy.deepcopy(original)
            self.item['assets'][index]['digest'] = 'invalid'
            with self.assertRaises(ValueError):
                self.publish()
            self.item = copy.deepcopy(original)
        self.assertFalse(self.writes)

    def test_wrong_tag_and_non_draft_block(self):
        with self.assertRaises(ValueError):
            self.publish('b' * 40)
        self.item['draft'] = False
        with self.assertRaises(ValueError):
            self.publish()
        self.assertFalse(self.writes)

    def test_upload_in_progress_blocks(self):
        self.item['assets'][1]['state'] = 'starter'
        with self.assertRaises(ValueError):
            self.publish()
        self.assertFalse(self.writes)

    def test_mutation_during_download_blocks(self):
        read = self.api

        def changing(path, *args, **kwargs):
            if path.startswith('releases/assets/'):
                self.item['body'] = 'new notes'
            return read(path, *args, **kwargs)

        self.api = changing
        with self.assertRaisesRegex(ValueError, 'changed'):
            self.publish()
        self.assertFalse(self.writes)

    def test_invalid_inner_files_even_with_fresh_checksum(self):
        target = 'darwin-arm64'
        name, _ = sdk.names(TAG, target)
        with zipfile.ZipFile(io.BytesIO(self.assets[2])) as zipped:
            files = {key: zipped.read(key) for key in zipped.namelist()}
        for key in ['include/MaiIM.h', 'LICENSE.MaiChat', 'lib/libMaiIM.a', 'extra']:
            out = io.BytesIO()
            with zipfile.ZipFile(out, 'w') as zipped:
                for entry, data in {**files, key: b'changed'}.items():
                    zipped.writestr(entry, data)
            data = out.getvalue()
            with self.assertRaises(ValueError):
                sdk.verify(TAG, target, COMMIT, data, f'{sdk.sha(data)}  {name}\n'.encode())

    def test_bad_sidecar_or_wrong_source(self):
        for commit, sidecar in [(COMMIT, b'wrong'), ('b' * 40, self.assets[3])]:
            with self.assertRaises(ValueError):
                sdk.verify(TAG, 'darwin-arm64', commit, self.assets[2], sidecar)

    def test_reject_swapped_architecture(self):
        for target, other in [('darwin-arm64', 'win32-x64'), ('win32-x64', 'darwin-arm64')]:
            with self.assertRaisesRegex(ValueError, 'architecture'):
                sdk.check_library(ar_fixture(other), target)


if __name__ == '__main__':
    unittest.main()
