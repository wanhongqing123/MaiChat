import io
import plistlib
import subprocess
from unittest import mock
import tempfile
import unittest
import zipfile
from pathlib import Path

import build as rtc


class SourceTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.folder = Path(tmp.name)
        (self.folder / 'LICENSE.md').write_text('test license')
        self.aar()

    def aar(self, abis=('armeabi-v7a', 'arm64-v8a')):
        jar = io.BytesIO()
        with zipfile.ZipFile(jar, 'w') as data:
            for name in ['org/webrtc/PeerConnection', 'org/webrtc/DataChannelJni', 'org/jni_zero/GEN_JNI', 'J/N']:
                data.writestr(name + '.class', bytes.fromhex('cafebabe0000003d'))
        with zipfile.ZipFile(self.folder / 'libwebrtc.aar', 'w') as data:
            data.writestr('AndroidManifest.xml', b'manifest')
            data.writestr('classes.jar', jar.getvalue())
            for abi in abis:
                code = 183 if abi == 'arm64-v8a' else 40
                data.writestr(f'jni/{abi}/libjingle_peerconnection_so.so',
                              b'\x7fELF' + bytes(14) + code.to_bytes(2, 'little'))

    def test_reject_chromium_25_and_placeholder_jni(self):
        import android_bindings
        for major, final in [(69, True), (61, False)]:
            jar = io.BytesIO()
            with zipfile.ZipFile(jar, 'w') as z:
                for name in ['org/webrtc/PeerConnection', 'org/webrtc/DataChannelJni', 'org/jni_zero/GEN_JNI', 'J/N']:
                    if name != 'J/N' or final:
                        z.writestr(name + '.class', bytes.fromhex('cafebabe000000') + bytes([major]))
            with self.assertRaises(ValueError):
                android_bindings.check_classes(jar.getvalue())

    def test_pin_matches_gitlink_and_upstream(self):
        self.assertEqual(rtc.revision(), rtc.git(rtc.MODULE, 'rev-parse', 'HEAD'))

    def test_no_binary_distribution_is_selected(self):
        for path, legacy in [('android/MaiChat/app/build.gradle', 'webrtc-sdk:android:'),
                             ('RemoteDesktop/fetch-apple.sh', 'stasel/WebRTC'),
                             ('desktop/scripts/prepare-windows-webrtc.py', 'shiguredo-webrtc-build'),
                             ('desktop/cmake/WebRtcWindows.cmake', '/webrtc/lib/webrtc.lib'),
                             ('RemoteDesktop/WebRTC.podspec', ':http')]:
            with self.subTest(path=path):
                self.assertNotIn(legacy, (rtc.ROOT / 'MaiChat' / path).read_text('utf8'))

    def test_wrong_commit_or_modified_artifact_fails(self):
        rtc.seal(self.folder, 'android', '1'*40)
        rtc.verify(self.folder, 'android', '1'*40)
        with self.assertRaises(ValueError):
            rtc.verify(self.folder, 'android', '2'*40)
        (self.folder / 'libwebrtc.aar').write_bytes(b'other')
        with self.assertRaises(ValueError):
            rtc.verify(self.folder, 'android', '1'*40)

    def test_link_and_lock_must_move_together(self):
        with mock.patch.object(rtc, 'git', return_value='160000 ' + '0'*40 + ' 0\tWebRTC'):
            with self.assertRaises(ValueError):
                rtc.revision()

    def test_apple_device_cannot_replace_simulator(self):
        sdk = self.folder / 'WebRTC.xcframework'
        sdk.mkdir()
        (self.folder / 'WebRTC.podspec').write_text('pod')
        libs = []
        for name, cpus in [('device', ['arm64']), ('simulator', ['arm64', 'x86_64'])]:
            folder = sdk / name / 'WebRTC.framework'
            folder.mkdir(parents=True)
            (folder / 'WebRTC').write_bytes(b'framework')
            entry = dict(SupportedPlatform='ios', LibraryIdentifier=name, SupportedArchitectures=cpus)
            if name == 'simulator':
                entry['SupportedPlatformVariant'] = name
            libs.append(entry)
            (sdk / 'Info.plist').write_bytes(plistlib.dumps(dict(AvailableLibraries=libs)))
            if name == 'device':
                with self.assertRaises(ValueError):
                    rtc.validate(self.folder, 'ios')
        rtc.validate(self.folder, 'ios')

    def test_windows_rejects_x86_and_stale_peer_header(self):
        dll = self.folder / 'maichat_webrtc.dll'
        (self.folder / 'maichat_webrtc.lib').write_bytes(b'library')
        for arch in (b'\x4c\x01', b'\x64\x86'):
            dll.write_bytes(bytes(60) + (64).to_bytes(4, 'little') + b'PE\0\0' + arch)
            if arch[0] == 0x4c:
                with self.assertRaises(ValueError):
                    rtc.validate(self.folder, 'windows')
        rtc.seal(self.folder, 'windows', '1'*40)
        with mock.patch.object(rtc, 'recipe', return_value='different'):
            with self.assertRaises(ValueError):
                rtc.verify(self.folder, 'windows', '1'*40)

    def test_generated_peer_does_not_modify_upstream_after_build_failure(self):
        original = (rtc.MODULE / 'BUILD.gn').read_bytes()
        work = self.folder / 'src'
        work.mkdir()
        root = work / 'BUILD.gn'
        root.write_bytes(original)
        def fail(*args):
            self.assertIn(b'rtc_shared_library("maichat_webrtc")', root.read_bytes())
            self.assertIn(b'"//:maichat_webrtc"', root.read_bytes())
            raise subprocess.CalledProcessError(1, 'gn')
        with mock.patch.object(rtc, 'gn', side_effect=fail):
            with self.assertRaises(subprocess.CalledProcessError):
                rtc.windows(work, self.folder, 1)
        self.assertEqual(original, root.read_bytes())

    def test_import_rejects_stale_download_and_keeps_working_sdk(self):
        import receive_android
        with tempfile.TemporaryDirectory() as target:
            dest = Path(target) / 'android'
            dest.mkdir()
            (dest / 'keep').write_bytes(b'previous')
            rtc.seal(self.folder, 'android', '1'*40)
            with self.assertRaises(ValueError):
                receive_android.install(self.folder, dest, '2'*40)
            self.assertEqual((dest / 'keep').read_bytes(), b'previous')
            with self.assertRaises(ValueError):
                receive_android.install(self.folder, dest, '1'*40)

    def test_import_accepts_only_the_matching_manual_workflow(self):
        import receive_android as pull
        run = dict(event='workflow_dispatch', head_branch='main', conclusion='success',
                   path=pull.WORKFLOW, head_repository={'full_name': pull.REPO}, head_sha='a'*40)
        self.assertEqual(pull.artifact_name(run), 'webrtc-android-' + 'a'*40)
        for key, other in [('event', 'pull_request'), ('head_branch', 'topic'),
                           ('conclusion', 'failure'), ('path', 'other.yml'),
                           ('head_repository', {'full_name': 'other/project'})]:
            with self.assertRaises(ValueError):
                pull.artifact_name(dict(run, **{key: other}))

    def test_import_validated_aar(self):
        import receive_android
        with tempfile.TemporaryDirectory() as target:
            dest = Path(target) / 'android'
            rtc.seal(self.folder, 'android', '1'*40)
            receive_android.install(self.folder, dest, '1'*40)
            rtc.verify(dest, 'android', '1'*40)

    def test_missing_abi_and_missing_license_fail(self):
        self.aar(['arm64-v8a'])
        with self.assertRaises(ValueError):
            rtc.seal(self.folder, 'android', '1'*40)
        self.aar()
        (self.folder / 'LICENSE.md').unlink()
        with self.assertRaises(ValueError):
            rtc.seal(self.folder, 'android', '1'*40)


if __name__ == '__main__':
    unittest.main()
