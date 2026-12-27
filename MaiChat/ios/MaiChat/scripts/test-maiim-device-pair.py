#!/usr/bin/env python3
"""Run the ordinary MaiIM UI test on two booted, disposable simulators."""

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


def run_client(source, role, device):
    # Each copy stays beside the original so __TESTROOT__ still resolves the
    # same app, runner and test bundle. Neither process rewrites Xcode's file.
    data = plistlib.loads(source.read_bytes())
    configs = data.get('TestConfigurations', [])
    targets = [t for cfg in configs for t in cfg['TestTargets']] if configs else list(data.values())
    runners = [t for t in targets if isinstance(t, dict) and 'TestBundlePath' in t
               and 'MaiChatUITests' in t['TestBundlePath']]
    if not runners:
        raise ValueError('Expected a MaiChat UI test run file')
    for runner in runners:
        runner.setdefault('EnvironmentVariables', {})['MAICHAT_TEST_PAIR_ROLE'] = role
    with tempfile.NamedTemporaryFile(dir=source.parent, suffix='.xctestrun') as copy:
        plistlib.dump(data, copy)
        copy.flush()
        result = subprocess.run([
            'xcodebuild', '-xctestrun', copy.name, '-destination', 'platform=iOS Simulator,id='+device,
            '-parallel-testing-enabled', 'NO', '-only-testing:'+TEST, 'test-without-building'
        ], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=270)
    verdict = [line for line in result.stdout.splitlines()
               if 'Test Case ' in line and TEST.split('/')[-1] in line and ' started.' not in line]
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
    parser.add_argument('ipad', help='UDID of the iPad simulator')
    args = parser.parse_args()
    devices = json.loads(subprocess.check_output(['xcrun','simctl','list','devices','booted','-j']))
    models = {d['udid']: d['deviceTypeIdentifier'].lower()
              for runtime in devices['devices'].values() for d in runtime}
    for role in ['iphone', 'ipad']:
        if role not in models.get(getattr(args, role), ''):
            parser.error('Expected a booted '+role+' simulator')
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
