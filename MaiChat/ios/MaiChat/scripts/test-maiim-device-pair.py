#!/usr/bin/env python3
"""Pair a disposable iPhone simulator with an iPad or a local Studio QA host."""

import argparse
from concurrent.futures import ThreadPoolExecutor
import json
import os
from pathlib import Path
import plistlib
import subprocess
import tempfile
import time
import urllib.request


ROOT = Path(__file__).resolve().parents[4]
TEST = 'MaiChatUITests/DesktopLoginUITests/testNativeChatTwoInstallationsShareReadProgress'
STUDIO_TEST = 'MaiChatUITests/DesktopLoginUITests/testPairedStudioOpensTheRequestedSession'


def run_client(source, role, device, studio_port=None):
    # Each copy stays beside the original so __TESTROOT__ still resolves the
    # same app, runner and test bundle. Neither process rewrites Xcode's file.
    data = plistlib.loads(source.read_bytes())
    configs = data.get('TestConfigurations', [])
    targets = [t for cfg in configs for t in cfg['TestTargets']] if configs else list(data.values())
    runners = [t for t in targets if isinstance(t, dict) and 'TestBundlePath' in t
               and 'MaiChatUITests' in t['TestBundlePath']]
    if not runners:
        raise ValueError('Expected a MaiChat UI test run file')
    test = STUDIO_TEST if studio_port else TEST
    for runner in runners:
        env = runner.setdefault('EnvironmentVariables', {})
        if studio_port:
            env['MAICHAT_STUDIO_PAIR_PORT'] = str(studio_port)
        else:
            env['MAICHAT_TEST_PAIR_ROLE'] = role
    with tempfile.NamedTemporaryFile(dir=source.parent, suffix='.xctestrun') as copy:
        plistlib.dump(data, copy)
        copy.flush()
        result = subprocess.run([
            'xcodebuild', '-xctestrun', copy.name, '-destination', 'platform=iOS Simulator,id='+device,
            '-parallel-testing-enabled', 'NO', '-only-testing:'+test, 'test-without-building'
        ], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=270)
    verdict = [line for line in result.stdout.splitlines()
               if 'Test Case ' in line and test.split('/')[-1] in line and ' started.' not in line]
    print(role, *verdict, flush=True)
    if result.returncode or len(verdict) != 1 or ' passed (' not in verdict[0]:
        for line in result.stdout.splitlines():
            if 'DesktopLoginUITests.swift:' in line and 'error:' in line:
                print(role, line.split('DesktopLoginUITests.swift:', 1)[1][:240], flush=True)
        raise RuntimeError(role + ' did not complete the pair test')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('xctestrun', type=Path)
    parser.add_argument('iphone', help='UDID of the iPhone simulator')
    parser.add_argument('ipad', nargs='?', help='UDID of the iPad simulator')
    parser.add_argument('--studio-port', type=int, help='Loopback port owned by the paired Studio test')
    args = parser.parse_args()
    if bool(args.ipad) == (args.studio_port is not None):
        parser.error('Specify either an iPad UDID or --studio-port')
    devices = json.loads(subprocess.check_output(['xcrun','simctl','list','devices','booted','-j']))
    models = {d['udid']: d['deviceTypeIdentifier'].lower()
              for runtime in devices['devices'].values() for d in runtime}
    for role in (['iphone', 'ipad'] if args.ipad else ['iphone']):
        if role not in models.get(getattr(args, role), ''):
            parser.error('Expected a booted '+role+' simulator')
    if args.studio_port is not None:
        if not 1 <= args.studio_port <= 65535:
            parser.error('Invalid Studio fixture port')
        # The desktop harness owns account and model lifetime for this test.
        # Never start a second server or take over its mailbox on the phone.
        return run_client(args.xctestrun.resolve(), 'iphone', args.iphone, args.studio_port)
    # The two actors meet via the local test account. Do not attach to a
    # different test's server or send synthetic actions through a proxy.
    local = urllib.request.build_opener(urllib.request.ProxyHandler({}))
    with subprocess.Popen(['node', 'services/auth/session-sync-ui-fixture.js'], cwd=ROOT,
                          env={**os.environ, 'MAICHAT_TEST_CHAT_PAIR':'1', 'MAIIM_ANDROID_FIXTURE':'0',
                               'MAICHAT_OWNED_SYNC_UI':'', 'MAICHAT_SYNC_UI_AUTH_PORT':'18190'}) as server:
        try:
            for _ in range(80):
                if server.poll() is not None:
                    raise RuntimeError('Local account fixture could not start')
                try:
                    with local.open('http://127.0.0.1:18190/test/status', timeout=1) as result:
                        if json.load(result).get('pairPid') == server.pid:
                            break
                except OSError:
                    pass
                time.sleep(.25)
            else:
                raise RuntimeError('Local account fixture not ready')
            with ThreadPoolExecutor(max_workers=2) as pool:
                tasks = [pool.submit(run_client,args.xctestrun.resolve(),role,getattr(args,role))
                         for role in ['iphone','ipad']]
                for task in tasks:
                    task.result()
        finally:
            server.terminate()


if __name__ == '__main__':
    main()
