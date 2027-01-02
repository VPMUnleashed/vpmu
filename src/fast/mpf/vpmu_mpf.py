# license:BSD-3-Clause
"""VPMU's start of an MPF game: MPF as its maker ships it, its FAST ports VPMU's links.

    python vpmu_mpf.py <mpf's own arguments>      e.g.  both <the set's zip> -t -c config.yaml,<VPMU's ports file>

The game's set is one file, its zip (VPMU_MPF_ZIP), which VPMU names as MPF's machine folder: first of all, this has
vpmu_set_zip (beside this file) make Python see the zip as a read-only folder, and, in MPF-MC's process, has
vpmu_mpf_zip.dll serve the files MPF-MC's media libraries open from it too. Nothing is unpacked; what the game would
write in its machine folder goes to VPMU's folder for it (VPMU_MPF_ZIP_WRITES). A folder of the user's own is run
as mpf is, in it. Before MPF starts, this puts vpmu_fast_link (beside this file) on pySerial's list of URL handlers,
so a FAST port the game's config names vpmu://net (or exp, rgb, seg) is VPMU's link to the board
(vpmu_fast_link/protocol_vpmu.py). The game's own files are not touched: VPMU names the ports in a config file of its
own, which MPF reads after the game's (-c config.yaml,<that file>).

A game that comes as MPF's production bundles (both <the set's zip> -P) has no config file to read VPMU's after: for one,
VPMU names the same kind of file in VPMU_MPF_BUNDLE, and vpmu_mpf_bundle (beside this file) puts it over the bundle.

`mpf both` runs the game in this process and MPF-MC in a child it spawns, which imports this file again (as
__mp_main__): the zip and the handler are set up there too, and only this process starts MPF. In the child, once
Kivy has made MPF-MC's window, VPMU's environment has this file look after it (see "MPF-MC's window" below).
"""

import os
import sys

_HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, _HERE)

if os.environ.get('VPMU_MPF_ZIP') and __name__ in ('__main__', '__mp_main__'):
    import vpmu_set_zip  # noqa: E402

    vpmu_set_zip.install(os.environ['VPMU_MPF_ZIP'], os.environ.get('VPMU_MPF_ZIP_WRITES') or None)
    if __name__ == '__mp_main__':
        vpmu_set_zip.native(_HERE)   # MPF-MC's: before Kivy and MPF-MC load SDL and GStreamer

import serial  # noqa: E402  (pySerial, MPF's own)

if 'vpmu_fast_link' not in serial.protocol_handler_packages:
    serial.protocol_handler_packages.append('vpmu_fast_link')

if os.environ.get('VPMU_MPF_BUNDLE') and __name__ in ('__main__', '__mp_main__'):
    import vpmu_mpf_bundle  # noqa: E402

    vpmu_mpf_bundle.install(os.environ['VPMU_MPF_BUNDLE'], os.environ.get('VPMU_MPF_ZIP') or os.path.abspath(sys.argv[2]),
                            __name__ == '__main__')


# ------------------------------------------------------------------------------------------------- MPF-MC's window
# In VPMU the game's screens go to PinMAME's displays, so MPF-MC's window must not be seen or take the focus (its
# keyboard map, the game's developer keys, would press switches, and Esc would end the game). In MPF-MC's process,
# once Kivy has made the window (importing kivy.core.window makes it):
#   VPMU_FAST_PARK      the window is kept left of every monitor (VPMU's config file has MPF-MC make it there), off the
#                       taskbar and never active (WS_EX_NOACTIVATE). It still draws.
#   VPMU_FAST_FRAMES    the name of VPMU's frame block (src/spooky/spooky_frames.h): each picture the window is about
#                       to show is read back (OpenGL, B G R x, rows from the bottom) into it, at most
#                       VPMU_FAST_FRAMES_HZ a second; VPMU cuts the game's screens out of it.
# Windows only, as VPMU's FAST host is; MPF-MC's Kivy draws with desktop OpenGL there (its glew backend).

_KEEP = []   # what Kivy holds only weakly (a bound method's object), kept for the process's life


def _log():
    import logging
    return logging.getLogger('vpmu')


class _AfterImport:
    """Calls then(module) once the module named has been imported, before whatever imported it goes on."""

    def __init__(self, name, then):
        self.name, self.then, self.done = name, then, False

    def find_spec(self, fullname, path=None, target=None):
        if fullname != self.name or self.done:
            return None
        self.done = True
        import importlib.machinery
        spec = importlib.machinery.PathFinder.find_spec(fullname, path)
        exec_module = getattr(spec.loader, 'exec_module', None) if spec else None
        if exec_module is None:
            return spec
        then = self.then

        def exec_then(module):
            exec_module(module)
            try:
                then(module)
            except Exception:  # noqa  (MPF-MC runs on without it)
                _log().exception('VPMU: MPF-MC\'s window is not looked after')
        spec.loader.exec_module = exec_then
        return spec


def _window_handle(window, user32):
    """The window's HWND: Kivy's, else this process's window of SDL's class."""
    try:
        hwnd = window.get_window_info().window
        if hwnd:
            return int(hwnd)
    except Exception:  # noqa
        pass
    import ctypes
    from ctypes import wintypes
    found, pid = [], os.getpid()

    def each(hwnd, _):
        owner = wintypes.DWORD()
        user32.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
        name = ctypes.create_unicode_buffer(64)
        if owner.value == pid and user32.GetClassNameW(hwnd, name, 64) and name.value == 'SDL_app':
            found.append(hwnd)
            return False
        return True
    user32.EnumWindows(ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)(each), 0)
    return found[0] if found else None


def _park(window):
    """The window left of every monitor, off the taskbar, never active."""
    import ctypes
    from ctypes import wintypes
    user32 = ctypes.WinDLL('user32', use_last_error=True)
    user32.GetWindowLongPtrW.restype = ctypes.c_ssize_t
    user32.GetWindowLongPtrW.argtypes = [wintypes.HWND, ctypes.c_int]
    user32.SetWindowLongPtrW.restype = ctypes.c_ssize_t
    user32.SetWindowLongPtrW.argtypes = [wintypes.HWND, ctypes.c_int, ctypes.c_ssize_t]
    user32.SetWindowPos.argtypes = [wintypes.HWND, wintypes.HWND] + [ctypes.c_int] * 4 + [ctypes.c_uint]
    user32.ShowWindow.argtypes = [wintypes.HWND, ctypes.c_int]
    user32.GetWindowRect.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.RECT)]
    user32.GetForegroundWindow.restype = wintypes.HWND
    hwnd = _window_handle(window, user32)
    if not hwnd:
        _log().warning('VPMU: MPF-MC\'s window was not found: not parked')
        return
    GWL_EXSTYLE, WS_EX_TOOLWINDOW, WS_EX_APPWINDOW, WS_EX_NOACTIVATE = -20, 0x80, 0x40000, 0x08000000
    SW_HIDE, SW_SHOWNOACTIVATE = 0, 4
    SWP_NOSIZE, SWP_NOZORDER, SWP_NOACTIVATE = 0x1, 0x4, 0x10
    had_focus = user32.GetForegroundWindow() == hwnd
    r = wintypes.RECT()
    user32.GetWindowRect(hwnd, ctypes.byref(r))
    width, height = r.right - r.left, r.bottom - r.top
    x = user32.GetSystemMetrics(76) - max(width, 0) - 64   # SM_XVIRTUALSCREEN: left of every monitor
    y = user32.GetSystemMetrics(77)                         # SM_YVIRTUALSCREEN
    ex = user32.GetWindowLongPtrW(hwnd, GWL_EXSTYLE)
    # hidden while its style changes, so the taskbar lets it go
    user32.ShowWindow(hwnd, SW_HIDE)
    user32.SetWindowLongPtrW(hwnd, GWL_EXSTYLE, (ex | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW) & ~WS_EX_APPWINDOW)
    user32.SetWindowPos(hwnd, None, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE)
    user32.ShowWindow(hwnd, SW_SHOWNOACTIVATE)
    _log().info('VPMU: MPF-MC\'s window parked at %d,%d (%dx%d)%s', x, y, width, height,
                ': it had the focus when made' if had_focus else '')


class _Pictures:
    """The window's pictures into VPMU's frame block, read back as each is about to be shown."""

    HEADER = 128            # spooky_frames::data_offset(): the header's 96 bytes, rounded up to 64
    MAGIC, VERSION = 0x52465053, 1
    BOTTOM_UP = 1           # spooky_frames::kBottomUp: OpenGL's rows
    GL_BGRA, GL_UNSIGNED_BYTE, GL_VIEWPORT = 0x80E1, 0x1401, 0x0BA2
    BURST = 2.0             # pictures taken at once when the window was quiet before

    def __init__(self, window, name, hz):
        import ctypes
        import mmap
        import struct
        self.struct = struct
        tag = 'Local\\' + name   # spooky_frames::os_name
        head = mmap.mmap(-1, self.HEADER, tagname=tag)
        magic, version, slot_bytes = struct.unpack_from('<III', head, 0)
        head.close()
        if magic != self.MAGIC or version != self.VERSION or not slot_bytes:
            raise RuntimeError('no frame block "%s"' % name)
        self.slot_bytes = slot_bytes
        self.block = mmap.mmap(-1, self.HEADER + 2 * slot_bytes, tagname=tag)
        self.base = ctypes.addressof(ctypes.c_char.from_buffer(self.block))
        gl = ctypes.WinDLL('opengl32')
        self.read = gl.glReadPixels
        self.read.argtypes = [ctypes.c_int] * 4 + [ctypes.c_uint] * 2 + [ctypes.c_void_p]
        self.read.restype = None
        self.get_ints = gl.glGetIntegerv
        self.get_ints.argtypes = [ctypes.c_uint, ctypes.POINTER(ctypes.c_int)]
        self.get_error = gl.glGetError
        self.get_error.restype = ctypes.c_uint
        self.viewport = (ctypes.c_int * 4)()
        self.window = window
        self.hz = hz
        self.credit, self.last = self.BURST, 0.0
        self.taken = 0
        self.spent = 0.0
        self.since = None
        self.problem = None
        self.name = name
        window.bind(on_flip=self.take)
        _KEEP.append(self)

    def said(self, what):
        if self.problem is None:
            self.problem = what
            _log().warning('VPMU: the window\'s picture: %s (said once)', what)

    def in_pace(self, now):
        """At most hz pictures a second on average. A game draws in bursts: one picture and, milliseconds later, the one
        that completes it. Going by the time since the last one taken would keep the first and lose the second."""
        if self.hz <= 0:
            return True
        self.credit = min(self.BURST, self.credit + (now - self.last) * self.hz)
        self.last = now
        if self.credit < 0.75:   # not 1: flips at hz itself come a little early now and then
            return False
        self.credit -= 1.0
        return True

    def take(self, *args):
        # never returns True: the window's own flip (the buffer swap) follows
        import time
        start = time.perf_counter()
        if not self.in_pace(start):
            # the window draws once more, and so on until a picture is taken: the last one before the game goes
            # quiet is never the one left out
            self.window.canvas.ask_update()
            return
        try:
            self.get_ints(self.GL_VIEWPORT, self.viewport)
            width, height = self.viewport[2], self.viewport[3]
            if width <= 0 or height <= 0 or width * 4 * height > self.slot_bytes:
                self.said('%dx%d does not fit the block' % (width, height))
                return
            s, b = self.struct, self.block
            i = 1 - (s.unpack_from('<I', b, 16)[0] & 1)    # the slot that is not the newest
            slot = 32 + 32 * i
            seq = s.unpack_from('<I', b, slot)[0]
            s.pack_into('<I', b, slot, (seq + 1) & 0xffffffff)   # odd: being written
            s.pack_into('<IIII', b, slot + 4, width, height, width * 4, self.BOTTOM_UP)
            self.read(0, 0, width, height, self.GL_BGRA, self.GL_UNSIGNED_BYTE, self.base + self.HEADER + i * self.slot_bytes)
            s.pack_into('<I', b, slot, (seq + 2) & 0xffffffff)   # even: whole
            s.pack_into('<I', b, 16, i)
            s.pack_into('<I', b, 20, (s.unpack_from('<I', b, 20)[0] + 1) & 0xffffffff)
        except Exception as e:  # noqa
            self.said('it cannot be read: %s' % e)
            return
        self.taken += 1
        now = time.perf_counter()
        self.spent += now - start
        if self.taken == 1:
            error = self.get_error()
            _log().info('VPMU: the window\'s picture: %dx%d into the block "%s"%s', width, height, self.name,
                        ', OpenGL error 0x%x' % error if error else '')
            self.spent, self.since = 0.0, now
        elif self.taken % 600 == 1:
            _log().info('VPMU: the window\'s picture: %d so far, %.2f ms each to read, %.1f a second', self.taken,
                        self.spent / 600 * 1000.0, 600 / (now - self.since))
            self.spent, self.since = 0.0, now
        if self.taken % 600 == 1:
            _set_zip_tick()


def _set_zip_tick():
    """the set's zip (vpmu_set_zip), every 600 pictures: its held lines and media counts to MPF-MC's log"""
    zip_layer = sys.modules.get('vpmu_set_zip')
    if zip_layer is not None:
        try:
            zip_layer.tick()
        except Exception as e:  # noqa
            _log().warning('VPMU: the set\'s zip: %s', e)


def _sound(module):
    """what MPF-MC plays, for PinMAME's sound (VPMU_FAST_SOUND: the ring), not for this computer's default sound device.
    Before anything of the game's starts SDL's sound (ffpyplayer does as it is imported, before Kivy's window): Kivy's own
    SDL2.dll is loaded here, where Kivy has just found its folder, and is the one that all of them get then"""
    ring = os.environ.get('VPMU_FAST_SOUND', '')
    if not ring:
        return
    try:
        import ctypes
        from kivy_deps import sdl2
        ctypes.WinDLL(next(f for f in (os.path.join(d, 'SDL2.dll') for d in sdl2.dep_bins) if os.path.isfile(f)))
        call = ctypes.CDLL(os.path.join(_HERE, 'vpmu_mpf_zip.dll')).vpmu_sound_into_ring
        call.argtypes = [ctypes.c_char_p, ctypes.c_wchar_p, ctypes.c_int, ctypes.c_wchar_p]
        if call(ring.encode('ascii'), 'SDL2.dll', 0, os.environ.get('VPMU_FAST_SOUND_LOG', '')):
            os.environ['SDL_AUDIODRIVER'] = 'wasapi'   # the one the ring stands behind; ffpyplayer sets DirectSound where there is none
        else:
            _log().warning('VPMU: MPF-MC plays on this computer\'s sound out')
    except Exception as e:  # noqa  (it plays all the same)
        _log().warning('VPMU: MPF-MC plays on this computer\'s sound out (%r)', e)


def _window_made(module):
    window = getattr(module, 'Window', None)
    if window is None:
        _log().warning('VPMU: Kivy made no window')
        return
    if os.environ.get('VPMU_FAST_PARK', '0') not in ('', '0'):
        _park(window)
    name = os.environ.get('VPMU_FAST_FRAMES', '')
    if name:
        try:
            hz = float(os.environ.get('VPMU_FAST_FRAMES_HZ', '60'))
        except ValueError:
            hz = 60.0
        _Pictures(window, name, hz)


if __name__ == '__mp_main__' and sys.platform == 'win32' and (
        os.environ.get('VPMU_FAST_FRAMES') or os.environ.get('VPMU_FAST_PARK', '0') not in ('', '0')):
    sys.meta_path.insert(0, _AfterImport('kivy.core.window', _window_made))


if __name__ == '__mp_main__' and sys.platform == 'win32' and os.environ.get('VPMU_FAST_SOUND'):
    sys.meta_path.insert(0, _AfterImport('kivy', _sound))


def _refused_at_once():
    """MPF connects to MPF-MC, which takes seconds to listen, and tries again each time it is refused. In Windows' container
    (VPMU_CONTAINER, src/vpmu_common/vpmu_container.h) a try that began before MPF-MC listens is not taken when it does, but
    ends after 20 s. So a try is refused at once here, not after Windows' own 2 s of trying, and MPF's next one gets through.
    """
    import ctypes
    import socket

    ioctl, made = ctypes.WinDLL('ws2_32').WSAIoctl, socket.socket.__init__
    ioctl.argtypes = [ctypes.c_size_t, ctypes.c_uint32, ctypes.c_void_p, ctypes.c_uint32, ctypes.c_void_p, ctypes.c_uint32,
                      ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p]
    # SIO_TCP_INITIAL_RTO with TCP_INITIAL_RTO_PARAMETERS: 300 ms (unused), TCP_INITIAL_RTO_NO_SYN_RETRANSMISSIONS
    once = ctypes.create_string_buffer(b'\x2c\x01\xfe\x00', 4)

    def init(self, family=-1, type=-1, proto=-1, fileno=None):  # pylint: disable=redefined-builtin
        made(self, family, type, proto, fileno)
        if fileno is None and self.type == socket.SOCK_STREAM and self.family in (socket.AF_INET, socket.AF_INET6):
            ioctl(self.fileno(), 0x98000011, once, 4, None, 0, ctypes.byref(ctypes.c_uint32()), None, None)

    socket.socket.__init__ = init


if __name__ == '__main__':
    if sys.platform == 'win32' and os.environ.get('VPMU_CONTAINER') == '1':
        _refused_at_once()
    from mpf.commands import run_from_command_line  # noqa: E402

    sys.argv[0] = 'mpf'
    run_from_command_line()
