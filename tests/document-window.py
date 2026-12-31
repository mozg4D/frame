"""Send Win32 messages only to our Frame window on a private inactive desktop.

Never switch desktops or move the system cursor. AttachThreadInput affects
only the two threads on that desktop during a modified shortcut. The test
does not emulate the physical device, focus transfer or the OS input queue.
"""
import ctypes as c
from ctypes import wintypes as w
import json
import os
from pathlib import Path
import subprocess
import sys
import time
import uuid

u = c.WinDLL('user32', use_last_error=True)
k = c.WinDLL('kernel32', use_last_error=True)


def proto(module, name, restype, *args):
    fn = getattr(module, name)
    fn.restype = restype
    fn.argtypes = args
    return fn


class Startup(c.Structure):
    _fields_ = [('cb', w.DWORD), ('reserved', w.LPWSTR), ('desktop', w.LPWSTR), ('title', w.LPWSTR),
              ('positionAndSize', w.DWORD * 6), ('fillAttribute', w.DWORD), ('flags', w.DWORD),
              ('show', w.WORD), ('reserved2', w.WORD), ('reserved3', c.c_void_p),
              ('stdin', w.HANDLE), ('stdout', w.HANDLE), ('stderr', w.HANDLE)]

class Process(c.Structure):
    _fields_ = [('process', w.HANDLE), ('thread', w.HANDLE), ('pid', w.DWORD), ('tid', w.DWORD)]



create = proto(k, 'CreateProcessW', w.BOOL, w.LPCWSTR, w.LPWSTR, c.c_void_p, c.c_void_p, w.BOOL,
               w.DWORD, c.c_void_p, w.LPCWSTR, c.POINTER(Startup), c.POINTER(Process))
newdesk = proto(u, 'CreateDesktopW', w.HANDLE, w.LPCWSTR, w.LPCWSTR, c.c_void_p, w.DWORD, w.DWORD, c.c_void_p)
setdesk = proto(u, 'SetThreadDesktop', w.BOOL, w.HANDLE)
getdesk = proto(u, 'GetThreadDesktop', w.HANDLE, w.DWORD)
closedesk = proto(u, 'CloseDesktop', w.BOOL, w.HANDLE)
close = proto(k, 'CloseHandle', w.BOOL, w.HANDLE)
wait = proto(k, 'WaitForSingleObject', w.DWORD, w.HANDLE, w.DWORD)
stop = proto(k, 'TerminateProcess', w.BOOL, w.HANDLE, w.UINT)
find = proto(u, 'FindWindowW', w.HWND, w.LPCWSTR, w.LPCWSTR)
owner = proto(u, 'GetWindowThreadProcessId', w.DWORD, w.HWND, c.POINTER(w.DWORD))
client = proto(u, 'GetClientRect', w.BOOL, w.HWND, c.POINTER(w.RECT))
visible = proto(u, 'IsWindowVisible', w.BOOL, w.HWND)
iconic = proto(u, 'IsIconic', w.BOOL, w.HWND)
dpi = proto(u, 'GetDpiForWindow', w.UINT, w.HWND)
send = proto(u, 'SendMessageTimeoutW', c.c_ssize_t, w.HWND, w.UINT, w.WPARAM, w.LPARAM, w.UINT, w.UINT, c.c_void_p)
attach = proto(u, 'AttachThreadInput', w.BOOL, w.DWORD, w.DWORD, w.BOOL)
setkeys = proto(u, 'SetKeyboardState', w.BOOL, c.c_void_p)
post = proto(u, 'PostMessageW', w.BOOL, w.HWND, w.UINT, w.WPARAM, w.LPARAM)
thread = k.GetCurrentThreadId()
original = getdesk(thread)
deskname = 'FrameTest-' + uuid.uuid4().hex
desk = newdesk(deskname, None, None, 0, 0x1ff, None)


def check(ok):
    if not ok:
        raise c.WinError(c.get_last_error())


def dispatch(msg, param=0, lp=0):
    pid = w.DWORD()
    if owner(hwnd, c.byref(pid)) != tid or pid.value != proc.pid or wait(proc.process, 0) != 258:
        raise RuntimeError('The isolated test window closed')
    check(send(hwnd, msg, param, lp, 2, 4000, None))


def point(x, y):
    if not (0 <= x < rect.right and 0 <= y < rect.bottom):
        raise ValueError('Point outside Frame')
    return x | (y << 16)


def key(vk, mod=0):
    keys = (c.c_ubyte * 256)()
    if mod:
        keys[mod] = keys[{17: 162, 18: 164}[mod]] = 128
        check(attach(thread, tid, True))
    try:
        if mod:
            check(setkeys(keys))
        dispatch(0x100, vk, 1)
        time.sleep(.09)
        dispatch(0x101, vk, 0xc0000001)
    finally:
        if mod:
            check(setkeys((c.c_ubyte * 256)()))
            dispatch(0x101, mod, 0xc0000001)  # Release the latched modifier before text input.
            attach(thread, tid, False)


# WM_MOUSEMOVE, WM_LBUTTONDOWN/UP, WM_RBUTTONDOWN/UP. Hold a drag
# across the Hub write attempt and release only when the driver requests it.
def act(what, *args):
    if what == 'move':
        dispatch(0x200, 0, point(*args))
    elif what == 'wheel':
        dispatch(0x20a, (args[0] * 120 & 0xffff) << 16)
    elif what == 'leave':
        dispatch(0x2a3)
    elif what == 'sweep':
        x, y, a, b, steps = args
        for i in range(1, steps + 1):
            dispatch(0x200, 0, point(x + (a - x) * i // steps, y + (b - y) * i // steps))
            time.sleep(.016)
    elif what in ('click', 'right', 'ctrl', 'shift'):
        down, up, button = (0x204, 0x205, 2) if what == 'right' else (0x201, 0x202, 1)
        mod = 8 if what == 'ctrl' else 4 if what == 'shift' else 0
        pt = point(*args)
        dispatch(0x200, mod, pt)
        dispatch(down, button | mod, pt)
        time.sleep(.12)
        dispatch(up, mod, pt)
    elif what == 'drag':
        x, y, a, b = args
        dispatch(0x201, 1, point(x, y))
        time.sleep(.12)
        for i in range(1, 6):
            dispatch(0x200, 1, point(x + (a - x) * i // 5, y + (b - y) * i // 5))
            time.sleep(.065)
    elif what == 'release':
        dispatch(0x202, 0, point(*args))
    elif what == 'unicode':
        key(ord('A'), 17)
        # A Unicode Win32 window receives one WM_CHAR per UTF-16 code unit.
        for unit in memoryview(args[0].encode('utf-16-le')).cast('H'):
            dispatch(0x102, unit, 1)
        time.sleep(.18)
    elif what in ('number', 'cancel-number'):
        key(ord('A'), 17)  # Replace the field contents, even when the caret starts at the end.
        for ch in ('99' if what == 'cancel-number' else args[0]):
            dispatch(0x102, ord(ch), 1)
        time.sleep(.16)
        key(27 if what == 'cancel-number' else 13)
    else:
        shortcuts = {'editable': (ord('C'),), 'undo': (ord('Z'), 17), 'redo': (ord('Y'), 17), 'group': (ord('G'), 18),
                     'collapse': (0x25,), 'expand': (0x27,), 'accept': (13, 17), 'escape': (27,)}
        key(*shortcuts[what])
    time.sleep(.14)

check(desk)
proc = Process()
try:
    hwnd = tid = None
    check(setdesk(desk))
    exe = Path(sys.argv[1]).resolve(strict=True)
    profile = Path(os.environ['LOCALAPPDATA']).resolve(strict=True)
    if (exe.name.lower() not in ('frame.exe', 'frame_native.exe')
            or not profile.name.startswith('test-hub-')
            or profile.parent != Path.cwd()
            or any(Path(os.environ[k]).resolve() != profile for k in ('USERPROFILE', 'APPDATA', 'HOME'))):
        raise ValueError('Expected the test editor and private profile')
    si = Startup()
    si.cb = c.sizeof(si)
    si.desktop = deskname
    si.flags = 1  # STARTF_USESHOWWINDOW
    shown = '--shown' in sys.argv[2:]
    si.show = 4 if shown else 0  # SW_SHOWNOACTIVATE on the private desktop, otherwise SW_HIDE
    check(create(str(exe), c.create_unicode_buffer(f'"{exe}"'), None, None, False,
                 subprocess.CREATE_NO_WINDOW, None, str(exe.parent), c.byref(si), c.byref(proc)))
    for _ in range(400):
        hwnd = find('FrameNativeWindowClass', None)
        if hwnd:
            break
        if wait(proc.process, 50) != 258:
            raise RuntimeError('Editor exited before window initialization')
    check(hwnd)
    pid = w.DWORD()
    tid = owner(hwnd, c.byref(pid))
    if pid.value != proc.pid:
        raise RuntimeError('Not the isolated process')
    if shown:
        for _ in range(200):
            if visible(hwnd) and not iconic(hwnd):
                break
            time.sleep(.05)
        else:
            raise RuntimeError('Expected a visible, non-minimized window on the private desktop')
    rect = w.RECT()
    check(client(hwnd, c.byref(rect)))
    if (rect.right, rect.bottom, dpi(hwnd)) != (1440, 860, 96):
        raise RuntimeError('Expected a 1440 x 860 client at 96 DPI')
    print(json.dumps(dict(pid=proc.pid, width=rect.right, height=rect.bottom, dpi=dpi(hwnd))), flush=True)
    for line in sys.stdin:
        event = json.loads(line)
        if event[0] == 'detached':
            main = hwnd
            try:
                hwnd = find('FrameNativeWindowClass', 'Perspective | Frame')
                check(hwnd and hwnd != main and owner(hwnd, c.byref(pid)) == tid and pid.value == proc.pid)
                act(*event[1:])
            finally:
                hwnd = main
        else:
            act(*event)
        print('true', flush=True)
finally:
    if proc.process:
        if wait(proc.process, 0) == 258:
            if hwnd and tid and owner(hwnd, c.byref(pid)) == tid and pid.value == proc.pid:
                post(hwnd, 0x10, 0, 0)  # WM_CLOSE
            if wait(proc.process, 1500) == 258:
                stop(proc.process, 0)
        wait(proc.process, 5000)
        close(proc.thread)
        close(proc.process)
    setdesk(original)
    closedesk(desk)
