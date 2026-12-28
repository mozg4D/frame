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

        def idle(label, seconds=5, motion=None, detached=False):
            before = gpu_ticks(pid)
            start = time.monotonic()
            if motion:
                route = ['detached'] if detached else []
                assert send(driver, [*route, 'sweep', *motion, 90])
            else:
                time.sleep(seconds)
            after = gpu_ticks(pid)
            assert before.keys() == after.keys(), 'GPU counter set changed'
            delta = {k: after[k] - v for k, v in before.items() if v != after[k]}
            print(f'{label} over {time.monotonic() - start:.2f}s, GPU {sum(delta.values()) / 10000:.4f} ms', flush=True)
            assert not delta, delta

        def expect_paint(label, before, start, budget):
            # The window may return from WM_MOUSEMOVE before Windows publishes
            # its GPU counters. Poll only the counters, with the original deadline.
            initial = sum(before.values())
            while True:
                delta = sum(gpu_ticks(pid).values()) - initial
                elapsed = time.monotonic() - start
                assert elapsed < budget, f'{label} missed {budget * 1000:g} ms, GPU delta {delta} ticks'
                if delta > 0:
                    print(f'{label}, GPU {delta / 10000:.4f} ms after {elapsed * 1000:.1f} ms', flush=True)
                    return
                time.sleep(min(.01, budget - elapsed))

        def hover(label, x, y):
            before = gpu_ticks(pid)
            start = time.monotonic()
            assert send(driver, ['move', x, y])
            expect_paint(label, before, start, .5)

        def image():
            # Screenshot readbacks submit GPU copies. Allow the driver to publish
            # their accounting before starting another measurement.
            png = rpc('frame_call', target=targets[0]['id'], tool='view.screenshot', args={})['data']
            time.sleep(.3)
            return png

        call('scene.new')
        assert call('scene.inspect')['result']['count'] == 0
        # Allow initial shader compilation and its progress label to finish.
        time.sleep(18)
        idle('Empty')
        idle('Empty viewport', motion=(200, 330, 900, 550))
        idle('Empty panel', motion=(1200, 140, 1390, 142))
        hover('Enter Cube button', 1200, 685)
        idle('Within Cube button', motion=(1193, 678, 1208, 692))
        hover('Leave Cube button', 200, 330)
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
        idle('Across cube and background', motion=(200, 330, 900, 550))
        original = image()
        hover('Enter Browser row', 1205, 41)
        idle('Within Browser row', motion=(1205, 41, 1310, 41))
        assert image() != original
        hover('Leave Browser row', 200, 330)
        assert image() == original

        before = gpu_ticks(pid)
        started = time.monotonic()
        send(driver, ['click', 1205, 41])  # First Browser row at DPR 1
        assert call('scene.inspect')['result']['selected'] == 1
        expect_paint('Selection including the test gesture', before, started, 1)
        print(f'Hub read {latency * 1000:.1f} ms, selection woke the GPU', flush=True)
        time.sleep(.6)
        send(driver, ['move', 210, 200])
        idle('Selected cube', motion=(210, 200, 420, 300))
        selected = image()
        hover('Enter gizmo', 593, 477)
        assert image() != selected
        hover('Leave gizmo', 370, 200)
        assert image() == selected
        call('view.set', single=False)
        time.sleep(.7)
        idle('Quad view', motion=(100, 90, 400, 150))
        call('view.set', single=True)
        time.sleep(.5)
        # Make the solid editable via Patch, then mesh. Test real component hits.
        for _ in range(2):
            send(driver, ['editable'])
            time.sleep(.4)
        assert call('scene.inspect')['result']['objects'][0]['type'] == 'mesh'
        call('view.set', mode='polygon')
        time.sleep(.8)
        mesh = image()
        hover('Enter polygon', 715, 400)
        idle('Within triangle', motion=(725, 410, 736, 418))
        assert image() != mesh
        send(driver, ['leave'])
        assert image() == mesh
        call('view.set', mode='object')
        call('scene.select', ids=[])
        time.sleep(.6)
        send(driver, ['move', 715, 400])
        send(driver, ['click', 715, 400])
        assert call('scene.inspect')['result']['selected'] == 1
        time.sleep(.6)

        def eye():
            return call('scene.inspect')['result']['view']['camera'][8:11]

        original_eye = eye()
        send(driver, ['move', 742, 402])
        send(driver, ['wheel', 1])
        assert eye() != original_eye
        send(driver, ['wheel', -1])
        assert max(abs(a - b) for a, b in zip(eye(), original_eye)) < .05
        print('Mouse leave, viewport selection and wheel reversal passed', flush=True)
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
        idle('Converged Render', motion=(210, 200, 420, 300))
        call('scene.new')
        call('view.set', index=0, single=True, shading='solid')
        time.sleep(.6)
        send(driver, ['click', 1175, 8])  # Open Perspective on the private desktop.
        time.sleep(.6)
        send(driver, ['leave'])
        idle('Detached viewport', motion=(100, 150, 610, 280), detached=True)
        send(driver, ['detached', 'leave'])
        call('scene.create', type='cube', name='Detached')
        time.sleep(1.5)
        idle('Detached after selection flash', motion=(160, 130, 620, 181), detached=True)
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
