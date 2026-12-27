"""Compile the WebRTC Java API for JDK 17 and finish the SDK's JNI Zero proxies.

The pinned upstream dist_jar uses Chromium's Java 25 and does not include the
per-APK generated bindings. Keep both GN-built native binaries unmodified.
"""
import io
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile


def check_classes(data):
    with zipfile.ZipFile(io.BytesIO(data)) as jar:
        for name in ('org/webrtc/PeerConnection.class', 'org/webrtc/DataChannelJni.class',
                     'org/jni_zero/GEN_JNI.class', 'J/N.class'):
            if name not in jar.namelist():
                raise ValueError('Incomplete WebRTC Java bindings: ' + name)
        for name in jar.namelist():
            if name.endswith('.class'):
                header = jar.read(name)[:8]
                if len(header) != 8 or header[:4] != b'\xca\xfe\xba\xbe' or int.from_bytes(header[6:], 'big') > 61:
                    raise ValueError('WebRTC requires JDK 17 compatible bytecode: ' + name)


def source_jar(archive, folder):
    paths = []
    with zipfile.ZipFile(archive) as jar:
        for name in jar.namelist():
            if '..' in name or not name.endswith('.java') or Path(name).is_absolute():
                raise ValueError('Unexpected JNI generator output')
            paths.append(Path(jar.extract(name, folder)))
    return paths


def declarations(src, temp):
    jni = src / 'third_party/jni_zero'
    roots = ('sdk/android/api', 'sdk/android/src/java', 'rtc_base/java/src', 'third_party/jni_zero/java/src')
    files = []
    inputs = []
    for root in roots:
        for path in sorted((src / root).rglob('*.java')):
            text = path.read_text('utf8')
            # The stock libjingle_peerconnection_so does not link the separate
            # libaom_av1_encoder_jni. Do not ship a public wrapper that cannot run.
            if 'org.junit.' in text or path.name == 'LibaomAv1Encoder.java':
                continue
            files.append(path)
            if '@NativeMethods' in text:
                inputs.extend(['--input-file', path.relative_to(src).as_posix()])
    tool = [sys.executable, jni / 'jni_zero.py']
    subprocess.run([*tool, 'from-source', '--allow-private-called-by-natives', '--use-proxy-hash',
                    '--jni-pickle', temp / 'api.jni.pickle', '--srcjar-path', temp / 'api.jar', *inputs],
                   cwd=src, check=True)
    (temp / 'api.json').write_text(json.dumps([str(temp / 'api.jni.pickle')]), 'utf8')
    subprocess.run([*tool, 'generate-final', '--use-proxy-hash', '--java-sources-file', temp / 'api.json',
                    '--srcjar-path', temp / 'final.jar'], cwd=src, check=True)
    # The second generator replaces the placeholder GEN_JNI class.
    files.extend(source_jar(temp / 'api.jar', temp / 'generated'))
    files.extend(source_jar(temp / 'final.jar', temp / 'generated'))
    sys.path.insert(0, str(src / 'build/android/gyp'))
    try:
        import java_cpp_enum
        headers = ['rtc_base/network_monitor.h', 'api/priority.h', 'api/video/video_frame_buffer.h']
        for name, data in java_cpp_enum.DoGenerate([str(src / path) for path in headers]):
            path = temp / 'generated' / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data if isinstance(data, bytes) else data.encode('utf8'))
            files.append(path)
    finally:
        sys.path.pop(0)
    return sorted(set(files))


def check_exports(aar, temp, nm):
    native = (temp / 'generated/J/N.java').read_text('utf8')
    methods = re.findall(r'public static native \S+ ([^\s(]+)\(', native)
    expected = {'Java_J_N_' + method.replace('_','_1').replace('$','_00024') for method in methods}
    if not expected:
        raise ValueError('JNI Zero generated no native declarations')
    for name in aar.namelist():
        if not name.endswith('.so'):
            continue
        path = temp / 'lib.so'
        path.write_bytes(aar.read(name))
        symbols = subprocess.check_output([nm, '-D', '--defined-only', path], text=True)
        actual = set(re.findall(r'\bJava_\S+', symbols))
        if expected != actual:
            raise ValueError(f'{name}: {len(expected-actual)} missing and {len(actual-expected)} extra JNI exports')
        print(name, len(actual), 'JNI exports verified')


def repack(src, aar_file, *, javac=None, android_jar=None, annotation_jar=None, nm=None):
    if not android_jar:
        android_jar, = (src / 'third_party/android_sdk/public/platforms').glob('android-*/android.jar')
    annotation_jar = annotation_jar or src / 'third_party/androidx/cipd/libs/androidx_annotation_annotation_jvm/annotation-jvm.jar'
    javac = javac or src / 'third_party/jdk/current/bin/javac'
    nm = nm or shutil.which('llvm-nm') or 'nm'
    with tempfile.TemporaryDirectory(dir=aar_file.parent) as scratch:
        temp = Path(scratch).resolve()
        sources = declarations(src, temp)
        args = temp / 'sources.txt'
        args.write_text('\n'.join('"' + p.as_posix() + '"' for p in sources), 'utf8')
        classes = temp / 'classes'
        subprocess.run([javac, '--release', '17', '-encoding', 'UTF-8', '-proc:none', '-parameters',
                        '-d', classes, '-classpath', os.pathsep.join(map(str, [android_jar, annotation_jar])),
                        '@' + str(args)], check=True)
        jar = io.BytesIO()
        with zipfile.ZipFile(jar, 'w', zipfile.ZIP_DEFLATED) as output:
            for path in sorted(classes.rglob('*.class')):
                output.writestr(path.relative_to(classes).as_posix(), path.read_bytes())
        check_classes(jar.getvalue())
        rebuilt = temp / 'libwebrtc.aar'
        with zipfile.ZipFile(aar_file) as original, zipfile.ZipFile(rebuilt, 'w', zipfile.ZIP_DEFLATED) as output:
            check_exports(original, temp, nm)
            for name in original.namelist():
                output.writestr(name, jar.getvalue() if name == 'classes.jar' else original.read(name))
        rebuilt.replace(aar_file)
