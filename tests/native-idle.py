"""Windows DX12 regression. Run python tests/native-idle.py [path to Frame.exe].

Use the release Hub, a private desktop and a visible, non-minimized editor.
Measure the editor's GPU engines, independent of desktop composition and other apps.
"""
import ctypes as c
from ctypes import wintypes as w
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import threading
import time

if os.name != 'nt':
    print('Windows GPU Engine counters required')
    sys.exit(77)

root = Path(__file__).resolve().parents[1]
release = root / 'native/build/ReleaseStandalone'
binary = Path(sys.argv[1] if len(sys.argv) > 1 else root / 'Frame.exe').resolve(strict=True)
pdh = c.WinDLL('pdh')


class Raw(c.Structure):
    _fields_ = [('status', w.DWORD), ('time', w.FILETIME), ('busy', c.c_int64),
                ('base', c.c_int64), ('count', w.DWORD)]


class Item(c.Structure):
    _fields_ = [('name', w.LPWSTR), ('value', Raw)]


def check(status):
    if status:
        raise RuntimeError(f'PDH failed with 0x{status & 0xffffffff:08x}')


def gpu_ticks(pid):
    # The raw numerator is cumulative GPU running time in 100 ns units.
    check(pdh.PdhCollectQueryData(query))
    size, count = w.DWORD(), w.DWORD()
    status = pdh.PdhGetRawCounterArrayW(counter, c.byref(size), c.byref(count), None)
    if status & 0xffffffff != 0x800007d2:  # PDH_MORE_DATA
        check(status)
    data = c.create_string_buffer(size.value)
    check(pdh.PdhGetRawCounterArrayW(counter, c.byref(size), c.byref(count), data))
    items = c.cast(data, c.POINTER(Item))[:count.value]
    engines = {i.name: i.value.busy for i in items if i.name.startswith(f'pid_{pid}_') and i.value.status <= 1}
    if not engines or not any(engines.values()):
        raise RuntimeError('Missing GPU activity for the isolated editor')
    return engines


def launch(*args):
    return subprocess.Popen(args, cwd=release, env=env, text=True, encoding='utf-8',
                            stdin=subprocess.PIPE, stdout=subprocess.PIPE, creationflags=subprocess.CREATE_NO_WINDOW)


def send(process, message):
    process.stdin.write(json.dumps(message) + '\n')
    process.stdin.flush()
    return json.loads(process.stdout.readline())


def rpc(name, **args):
    reply = send(hub, dict(jsonrpc='2.0', id=1, method='tools/call', params=dict(name=name, arguments=args)))
    result = reply['result']
    if result.get('isError'):
        raise RuntimeError(result['content'][0]['text'][:300])
    return json.loads(result['content'][0]['text'])


def exercise():
    inventory = rpc('frame_targets')
    discovery = json.loads((Path(profile) / 'Frame/hub.json').read_text())
    assert not inventory['targets'] and discovery['pid'] == hub.pid and discovery['port'] == inventory['hubPort']
    driver = launch(sys.executable, '-u', root / 'tests/document-window.py', binary, '--shown')
    try:
        window = json.loads(driver.stdout.readline())
        pid = window['pid']
        print('Win32', window, flush=True)
        for _ in range(200):
            targets = [t for t in rpc('frame_targets')['targets'] if t['kind'] == 'native' and t['pid'] == pid]
            if targets:
                break
            time.sleep(.15)
        assert len(targets) == 1

        def call(tool, **args):
            reply = rpc('frame_call', target=targets[0]['id'], tool=tool, args=args)
            assert reply['ok'], reply
            return reply

        def idle(label, seconds=5):
            before = gpu_ticks(pid)
            time.sleep(seconds)
            after = gpu_ticks(pid)
            assert before.keys() == after.keys(), 'GPU counter set changed'
            delta = {k: after[k] - v for k, v in before.items() if v != after[k]}
            print(f'{label} over {seconds}s, GPU {sum(delta.values()) / 10000:.4f} ms', flush=True)
            assert not delta, delta

        call('scene.new')
        assert call('scene.inspect')['result']['count'] == 0
        # Allow initial shader compilation and its progress label to finish.
        time.sleep(18)
        idle('Empty')
        before = gpu_ticks(pid)
        started = time.monotonic()
        call('scene.inspect')
        latency = time.monotonic() - started
        time.sleep(.35)
        assert latency < .5 and gpu_ticks(pid) == before, 'Read woke rendering or missed the 500 ms budget'
        call('scene.create', type='cube', name='Idle')
        call('scene.select', ids=[])
        path = Path(profile) / 'idle.hash'
        call('scene.save', path=str(path))
        stamp = json.loads(call('scene.file')['message'])
        assert path.stat().st_size and not stamp['rootModified'] and stamp['baseVersion'] == stamp['diskVersion']
        time.sleep(1.5)
        state = call('scene.inspect')['result']
        assert state['count'] == 1 and state['selected'] == 0
        idle('Cube with file watcher')

        before = gpu_ticks(pid)
        started = time.monotonic()
        send(driver, ['click', 1205, 41])  # First Browser row at DPR 1
        assert call('scene.inspect')['result']['selected'] == 1
        assert time.monotonic() - started < 1, 'Selection missed the 1 s budget including the 260 ms test gesture'
        assert sum(gpu_ticks(pid).values()) > sum(before.values()), 'Input failed to wake the GPU'
        print(f'Hub read {latency * 1000:.1f} ms, selection woke the GPU', flush=True)
        call('animation.play')
        time.sleep(.4)
        call('animation.pause')
        timeline = json.loads(call('animation.inspect')['message'])
        assert timeline['frame'] > 0 and not timeline['playing']
        time.sleep(1)
        idle('Paused', 2)
        call('view.set', shading='render')
        time.sleep(5)
        idle('Render', 3)
    finally:
        driver.stdin.close()
        driver.wait(timeout=12)


query, counter = w.HANDLE(), w.HANDLE()
check(pdh.PdhOpenQueryW(None, 0, c.byref(query)))
try:
    check(pdh.PdhAddEnglishCounterW(query, r'\GPU Engine(*)\Utilization Percentage', 0, c.byref(counter)))
    with tempfile.TemporaryDirectory(prefix='test-hub-', dir=release) as profile:
        env = dict(os.environ, LOCALAPPDATA=profile, APPDATA=profile, HOME=profile, USERPROFILE=profile)
        hub = launch(release / 'frame-hub.exe', '--port=0')
        watchdog = threading.Timer(100, hub.kill)
        watchdog.start()
        try:
            exercise()
        finally:
            watchdog.cancel()
            hub.stdin.close()
            hub.wait(timeout=10)
finally:
    pdh.PdhCloseQuery(query)
