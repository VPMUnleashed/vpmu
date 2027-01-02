# license:BSD-3-Clause
#
# VPMU's P-ROC subsystem - the host of a P-ROC game written in Python (procgame, SkeletonGame): the program
# the library starts, beside it, with the set's Python. It runs the game's own code as the maker ships it,
# untouched, and gives it the cabinet it expects:
#
#   - The set as one file. When the code folder is inside the set's zip (<set>.zip\game\houdini), the game runs
#     from the zip itself, which is mapped once, read-only, and never unpacked: its modules are imported from it,
#     open() and os.* see its files and folders, and SDL's loaders (PySDL2's) take a file's bytes where they lie.
#   - The cabinet's paths. /game/code (or the title's own folder there, /game/houdini, /game/hw/hotWheels) is the
#     set's code folder; what the game writes there goes in the state folder's code\ (houdini\) instead, read back from
#     there (the set stays as the ROM builder made it). The rest of /game is the state folder (PinMAME's
#     nvram\<set>), and so is the rest of the set's game\ folder, which a path relative to the code folder
#     reaches (../local_config); any other root path (/sbin, /etc, /boot...) goes below the state folder's
#     vpmu\root, so nothing lands at the root of a drive. Relative paths start in the code folder, as on the
#     cabinet. On Linux and macOS a root path is also this computer's own (Python's files, the set's): it is read
#     where it is, unless the game wrote its own copy; what the game writes, removes, renames or changes outside
#     the state folder goes below vpmu/root instead, so this computer's files are never changed.
#   - No shell. The cabinet's game runs maintenance from its start-up (rm -rf, cp into /sbin and /boot, mount,
#     killall, reboot when it decides to update) and calls sync after its saves: every os.system, os.popen,
#     subprocess, os.spawn*/exec*, os.startfile and os.kill is refused and logged, never run: a program the
#     game or Python's own library asks for ends at once, exit code 1 and no output (subprocess.Popen,
#     subprocess.call, os.system, os.popen); os.spawn*/exec*, os.startfile and os.kill raise.
#   - Its start as the cabinet's start-up ends, <module>.<function>(<module>.<argument>), and not the module's
#     __main__, which is the cabinet maintenance; with the environment the start-up sets first (Hot Wheels'
#     USING_AVCONTROLLER) and the start-up's other arguments (its loop period).
#   - write_i2c_data(device << 9 | register, byte), which the cabinet's pinproc has and pypinproc does not (procgame's
#     rgb_led, Hot Wheels' LED boards): the P3-ROC's I2C module's write_data(7, ...), as Houdini's servos write it.
#   - The aux port's output command of a PDB machine (Lebowski's bowling alley and rug), which pypinproc builds for
#     the WPC alphanumeric and Stern machines only: the cabinet's pinproc builds it for a PDB machine too, with the
#     data and delay given, no extra data, no enables, no mux enables (VPMU_PROC_STANDINS aux).
#   - os.fdatasync where the OS has none (Windows): the game's saves call it. One of the same file every second does not
#     wait for the disk.
#   - The cabinet's locale names (en_US.UTF-8) as Windows names them, when Windows does not take them.
#   - locale.format, which Python 3.12 took out (Galactic Tank Force's high scores call it): locale.format_string, the
#     same call.
#   - Its time formats ('%-M:%S') and times before 1970, which Windows' C library refuses.
#   - The cabinet's own settings file, which the game reads before its update's, made once as a new cabinet has
#     it, from one of the update's with a few keys changed (VPMU_PROC_CONFIG).
#   - A game that draws its own windows with PySDL2: they stay hidden, and each frame is taken as the game shows
#     it, into the library's block for that window (spooky_frames.h), for PinMAME's screen (VPMU_PROC_FRAMES).
#   - A game that draws its window with pygame (SDL 1.2): off screen, with SDL's dummy video driver (which its start
#     sets), at 32 bits; each frame goes to the library's block as the game shows it. Where it would place its window
#     (user32 on Windows) it places none. A surface made with no depth while no window is open has the desktop's 32
#     bits, as on the cabinet (Bride of Pinbot 2.0's main process draws so; its display process has the window), not
#     the dummy driver's 8 (VPMU_PROC_STANDINS pygame).
#   - pygame's image and font loaders, numpy.fromfile and sqlite3.connect on the paths as open() has them: a file of
#     the set from its zip, the database where the game's writes go (VPMU_PROC_STANDINS pygame, numpy, sqlite).
#   - A start that is the module's __main__ (module:__main__:word:word...), as a PyInstaller program's script runs on
#     its cabinet: run with its command line, the words after __main__.
#   - The cabinet's pywin32, which a game that knows it runs on Windows calls (its priority, the disk's free space,
#     the drives a USB stick may be on): it changes nothing and finds no USB stick (VPMU_PROC_STANDINS pywin32).
#   - A game's parts that are processes of their own (multiprocessing.Process, talking through a Pipe): threads of the
#     game's own process here (VPMU_PROC_STANDINS multiprocessing).
#   - The maker's PinMAME, which the game's menu runs for the original game (Bride of Pinbot 2.0's 1991 game): its
#     os.system runs it with the game's own command line from the player beside VPMU, its window out of sight, and
#     the game takes that window's picture as on the cabinet; the maker's window script is not run (VPMU_PROC_STANDINS
#     pinmame).
#   - Files the cabinet has below /game that the game reads and its update does not bring, made empty once
#     (VPMU_PROC_FILES).
#   - A game that plays videos with ffpyplayer in processes of its own (Rick and Morty): VPMU's decoder stands in for
#     the player and reads them where they lie, in the set's zip, and a thread runs what the process would
#     (VPMU_PROC_PLAYER).
#   - A topper that is a board on a USB serial line of its own (Alice Cooper's: the first of /dev/ttyUSB0 to 9 that opens,
#     commands of three letters, no answers): pyserial finds it on /dev/ttyUSB0, and what the game writes to it goes to
#     VPMU on the board's link (VPMU_PROC_STANDINS topper).
#   - /proc/meminfo and os.getloadavg, which that game logs, where the OS has none (Windows).
#
# The library sets it up through the environment:
#   VPMU_PROC_CODE    the game's code folder (the cabinet's /game/code), or that folder inside the set's zip
#   VPMU_PROC_GAME    the set's game folder (the cabinet's /game) when the code folder is deeper in it than one
#                     folder (/game/hw/hotWheels); else the code folder's parent
#   VPMU_PROC_TRACE   1: every file the game reads from its code folder goes in the log (to compare two runs)
#   VPMU_PROC_STATE   the state folder (the cabinet's /game, but code/)
#   VPMU_PROC_START   [NAME=value ...] module:function:argument[:more], e.g. ACGame:run_proc_game:ACGame; an
#                     argument module.name is that module's; more: the call's other arguments, Python literals; or
#                     module:__main__[:word...], the module run as __main__ with those words its command line
#   VPMU_PROC_PATH    folders put first on sys.path (pinproc's), separated by os.pathsep
#   VPMU_PROC_IMPORT  folders below /game, by commas, '.' for /game itself (set by the game's own VPMU_PROC_START),
#                     that hold the game's code beside its code folder: the cabinet's start-up script and the framework
#                     it imports (Galactic Tank Force's /game/launcher.py, /game/procgame, /game/ApiLib, which run the
#                     game in /game/tank). They go on sys.path after the code folder, and their files are read from the
#                     set as the code folder's are: what the game writes there goes in the state folder, read back
#                     from there. A Python of VPMU's own that keeps its packages beside it (Lib\site-packages, where
#                     Python's embeddable build does not look) has them on sys.path too
#   VPMU_PROC_LOG     this host's log
#   VPMU_PROC_LOG_PIPE the library's pipe for that log (a handle; on Linux a descriptor): the library writes the file
#   VPMU_PROC_LINK    the board's link, for VPMU's stand-in for the USB chip's library (not read here)
#   VPMU_PROC_CONFIG  <file below /game>=<file below the code folder, or none>;<key.path>=<YAML value>;... (an
#                     empty value: the key left out)
#   VPMU_PROC_FILES   <file below /game>,... made empty when it is not there (Lebowski's serial)
#   VPMU_PROC_STANDINS which of the stand-ins above marked so the game gets (aux, pygame, numpy, sqlite, pywin32,
#                     multiprocessing, topper, by commas; set by the game's own VPMU_PROC_START): a game that names none runs as
#                     it did before them, and numpy, which VPMU's Python carries for such a game, is hidden from it
#                     (pygame imports numpy when it is there)
#   VPMU_PROC_FRAMES  <block>=<width>x<height> ..., the game's windows by their size
#   VPMU_PROC_DISPLAY the display link's port: the master volume the game sets with amixer goes there (without it, to
#                     the game's own mixer: own_mixer); <port>=<other>: the link is on another port, where the game's
#                     connections to <port> go
#   VPMU_PROC_DISPLAY_OWN  1: a display program of the game's own is there, which may end: the game then connects again, and
#                     what it had set is told to the display that takes its place
#   VPMU_PROC_PLAYER  ffpyplayer: the game's videos as above (set by the game's own VPMU_PROC_START)
#   VPMU_PROC_MUTE    1: the maker's PinMAME runs silent (a headless run)
#   VPMU_PROC_PINMAME_AT x,y: where the maker's PinMAME's window goes (to look at it); else behind VPX's window
#   VPMU_PROC_LIFELINE Linux, a game with no display: the pipe's end whose closing ends the game
#
# Python 2.7 and 3.

import os, sys, io, time, errno, shutil, subprocess, traceback, locale, struct, marshal, types

try:
    import __builtin__ as builtins
except ImportError:
    import builtins
try:
    _text = basestring
except NameError:
    _text = str

CODE = os.path.abspath(os.environ['VPMU_PROC_CODE'])
STATE = os.path.abspath(os.environ['VPMU_PROC_STATE'])
START = os.environ['VPMU_PROC_START']
LOG = os.environ.get('VPMU_PROC_LOG') or os.path.join(STATE, 'vpmu', 'host.log')
GAME = os.path.abspath(os.environ.get('VPMU_PROC_GAME') or os.path.dirname(CODE))   # the set's game\ folder
CODE_PARTS = os.path.relpath(CODE, GAME).replace('\\', '/').split('/')   # the cabinet's /game/<CODE_PARTS...>
if not CODE_PARTS or CODE_PARTS[0] in ('', '.', '..'):
    GAME, CODE_PARTS = os.path.dirname(CODE), [os.path.basename(CODE)]
OVERLAY = os.path.join(STATE, *CODE_PARTS)
ROOT = os.path.join(STATE, 'vpmu', 'root')
MEMINFO = os.path.join(ROOT, 'proc', 'meminfo')     # the cabinet's /proc/meminfo
WINDOWS = os.name == 'nt'
PY2 = sys.version_info[0] == 2
# what time spans are measured by: a monotonic clock (setting the date does not move it), to the microsecond. Python 2 has
# none: time.clock on Windows (the performance counter; time.time moves in 15.6 ms steps there), time.time elsewhere
monotonic = time.clock if WINDOWS and PY2 else time.time if PY2 else time.perf_counter
TRACE = os.environ.get('VPMU_PROC_TRACE') == '1'
STANDINS = set()   # VPMU_PROC_STANDINS, filled by main() once the start's words have set the environment
SHARED = []        # VPMU_PROC_IMPORT's folders of the set's game folder, filled by main() as STANDINS is

# the functions as Python has them, before they are wrapped
_open, _io_open, _os_open = builtins.open, io.open, os.open
_exists, _lexists, _isdir, _isfile = os.path.exists, os.path.lexists, os.path.isdir, os.path.isfile
_listdir, _makedirs, _remove, _rename = os.listdir, os.makedirs, os.remove, os.rename
_stat, _access, _getcwd, _abspath = os.stat, os.access, os.getcwd, os.path.abspath

for d in (STATE, ROOT, os.path.dirname(LOG)):
    if not _isdir(d): _makedirs(d)
_log = os.environ.pop('VPMU_PROC_LOG_PIPE', '')
if _log:        # a line waits for no disk, as the game's own output (proc_log.h)
    _log = int(_log)
    if WINDOWS:
        import msvcrt
        _log = msvcrt.open_osfhandle(_log, os.O_TEXT)
    _log = os.fdopen(_log, 'w')
else:
    _log = _open(LOG, 'a')

def note(s):
    _log.write('%s %s\n' % (time.strftime('%H:%M:%S'), s))
    _log.flush()


# --- the set as one file: a code folder inside <set>.zip is read from the zip, mapped once, never unpacked
def split_zip(p):
    """the zip a path is inside (the path below a zip file), or None"""
    head = os.path.normpath(p)
    while not _isfile(head):
        if _isdir(head): return None
        up = os.path.dirname(head)
        if up == head: return None
        head = up
    return head if head.lower().endswith('.zip') and _key(head) != _key(p) else None

class SetZip(object):
    """the set's zip: its files and folders by path, a stored file's bytes in place in a read-only mapping"""
    def __init__(self, path):
        import zipfile, threading
        self.path, self.files, self.dirs, self.at, self.fp = path, {}, {'': {}}, {}, None
        self.lock = threading.Lock()
        self.zip = zipfile.ZipFile(path)
        for i in self.zip.infolist():
            parts = [x for x in i.filename.replace('\\', '/').split('/') if x]
            if not parts: continue
            folder = i.filename.endswith('/')
            for n in range(len(parts)):
                self.dirs.setdefault(self._k(parts[:n]), {})[self._k(parts[n:n + 1])] = parts[n]
                if n < len(parts) - 1 or folder: self.dirs.setdefault(self._k(parts[:n + 1]), {})
            if not folder: self.files[self._k(parts)] = i
        self.base = self._map()

    @staticmethod
    def _k(parts):
        k = '/'.join(parts)
        return k.lower() if WINDOWS else k

    def key(self, p):
        """an absolute path's key in the zip: None when it is not inside it, '' for the zip itself"""
        if not isinstance(p, _text): return None
        k, z = _key(p), _key(self.path)
        if k == z: return ''
        return k[len(z) + 1:].replace(os.sep, '/') if k.startswith(z + os.sep) else None

    def entry(self, p):
        k = self.key(p)
        return None if k is None else self.files.get(k)

    def isdir(self, p):
        k = self.key(p)
        return k is not None and k in self.dirs

    def names(self, p):
        return list(self.dirs.get(self.key(p), {}).values())

    def stat(self, p):
        """a file's or a folder's stat, as a read-only file system would have it; None when it is not in the zip"""
        i = self.entry(p)
        if i is not None:
            t = time.mktime(i.date_time + (0, 0, -1))
            return os.stat_result((0o100444, 0, 0, 1, 0, 0, i.file_size, t, t, t))
        if self.isdir(p):
            t = _stat(self.path).st_mtime
            return os.stat_result((0o40555, 0, 0, 1, 0, 0, 0, t, t, t))
        return None

    def offset(self, i):
        """where a file's bytes start in the zip (after its local header)"""
        at = self.at.get(i.filename)
        if at is None:
            h = self._bytes(i.header_offset, 30)
            if h[:4] != b'PK\x03\x04': raise IOError(errno.EIO, "the set's zip is damaged at " + i.filename)
            n, e = struct.unpack('<HH', h[26:30])
            at = self.at[i.filename] = i.header_offset + 30 + n + e
        return at

    def _bytes(self, at, n):
        import ctypes
        if self.base: return ctypes.string_at(self.base + at, n)
        with self.lock:
            self.fp.seek(at)
            return self.fp.read(n)

    def read(self, i):
        if i.compress_type == 0: return self._bytes(self.offset(i), i.file_size)
        with self.lock:
            return self.zip.read(i)

    def address(self, i):
        """a stored file's bytes in the mapping; None for a compressed file, or when the zip is not mapped"""
        return self.base + self.offset(i) if self.base and i.compress_type == 0 else None

    def prefetch(self, i):
        """a file that is read as it plays (music, a font): the system reads all of it into memory now, in the
        background, in large reads, so a read as it plays never waits for the disk (a mapping has no read-ahead)"""
        at = self.address(i)
        if at is None or not i.file_size: return
        import ctypes
        start = at & ~0xFFFF
        size = at + i.file_size - start
        try:
            if WINDOWS:
                if not hasattr(self, '_range'):
                    class _Range(ctypes.Structure):
                        _fields_ = [('VirtualAddress', ctypes.c_void_p), ('NumberOfBytes', ctypes.c_size_t)]
                    k = ctypes.WinDLL('kernel32')
                    k.GetCurrentProcess.restype = ctypes.c_void_p
                    k.PrefetchVirtualMemory.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(_Range),
                                                        ctypes.c_ulong]
                    self._range, self._k = _Range, k
                r = self._range(start, size)
                self._k.PrefetchVirtualMemory(self._k.GetCurrentProcess(), 1, ctypes.byref(r), 0)
            else:
                if not hasattr(self, '_libc'):
                    self._libc = ctypes.CDLL(None)
                    self._libc.madvise.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_int]
                self._libc.madvise(start, size, 3)        # MADV_WILLNEED
        except Exception as e:
            note('no read-ahead for %s (%s)' % (i.filename, e))

    def _map(self):
        """the whole zip, mapped read-only for as long as the game runs: its address; 0 when it cannot be (then
        a file's bytes are read from the zip as it is opened)"""
        import ctypes
        try:
            size = _stat(self.path).st_size
            if ctypes.sizeof(ctypes.c_void_p) < 8: raise OSError('a 32-bit Python')
            fail = ctypes.c_void_p(-1).value
            if WINDOWS:
                k = ctypes.WinDLL('kernel32', use_last_error=True)
                u32, ptr = ctypes.c_uint32, ctypes.c_void_p
                k.CreateFileW.restype = k.CreateFileMappingW.restype = k.MapViewOfFile.restype = ptr
                k.CreateFileW.argtypes = [ctypes.c_wchar_p, u32, u32, ptr, u32, u32, ptr]
                k.CreateFileMappingW.argtypes = [ptr, ptr, u32, u32, u32, ctypes.c_wchar_p]
                k.MapViewOfFile.argtypes = [ptr, u32, u32, u32, ctypes.c_size_t]
                path = self.path.decode(sys.getfilesystemencoding()) if PY2 and isinstance(self.path, str) else self.path
                h = k.CreateFileW(path, 0x80000000, 0x1 | 0x4, None, 3, 0x80, None)   # read; others may read
                if not h or h == fail: raise OSError('CreateFileW: error %d' % ctypes.get_last_error())
                m = k.CreateFileMappingW(h, None, 0x02, 0, 0, None)                    # PAGE_READONLY
                if not m: raise OSError('CreateFileMappingW: error %d' % ctypes.get_last_error())
                base = k.MapViewOfFile(m, 0x0004, 0, 0, 0)                             # FILE_MAP_READ
                if not base: raise OSError('MapViewOfFile: error %d' % ctypes.get_last_error())
            else:
                libc = ctypes.CDLL(None, use_errno=True)
                libc.mmap.restype = ctypes.c_void_p
                libc.mmap.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_int, ctypes.c_int, ctypes.c_int,
                                      ctypes.c_long]
                fd = _os_open(self.path, os.O_RDONLY)
                try:
                    base = libc.mmap(None, size, 1, 1, fd, 0)                          # PROT_READ, MAP_SHARED
                finally:
                    os.close(fd)
                if not base or base == fail: raise OSError('mmap: errno %d' % ctypes.get_errno())
            return base
        except Exception as e:
            note("the set's zip is read as files are opened, not mapped (%s)" % e)
            self.fp = _open(self.path, 'rb')
            return 0

class SetBytes(io.BytesIO):
    """a file of the set's zip, open to read, as Python 2's open() gives a file: its bytes, its name and mode"""
    def __init__(self, data, name, mode):
        io.BytesIO.__init__(self, data)
        self.name, self.mode = name, mode

def set_file(i, path, mode, text_io, k):
    data = SET.read(i)
    if text_io and 'b' not in mode:
        return io.TextIOWrapper(SetBytes(data, path, mode), encoding=k.get('encoding'), errors=k.get('errors'),
                                newline=k.get('newline'))
    if 'b' not in mode and (WINDOWS or 'U' in mode):      # Python 2's text mode, as it reads a file here
        data = data.replace(b'\r\n', b'\n')
        if 'U' in mode: data = data.replace(b'\r', b'\n')
    return SetFile.make(data, path, mode) if PY2 and not text_io else SetBytes(data, path, mode)

def _key(p):
    return os.path.normcase(os.path.normpath(p))

_zip = split_zip(CODE)
SET = SetZip(_zip) if _zip else None
CWD = [CODE]            # with the set as one file, the game's working folder (a folder of the zip, too)
_missed = [0]

def traced(what, path):
    """VPMU_PROC_TRACE: a file the game reads from its code folder; with the set as one file, one it misses"""
    rel = code_part(path)
    if rel is None: return
    if TRACE: note('%s %s' % (what, rel.replace(os.sep, '/')))
    elif what == 'missing' and _missed[0] < 40:
        _missed[0] += 1
        note('not in the set: %s' % rel)


# --- the paths
def cabinet(p):
    """a cabinet path as the path it is here; any other path as it is"""
    q = p.replace('\\', '/') if WINDOWS else p
    if not q.startswith('/') or q.startswith('//'): return p
    parts = [x for x in q.split('/') if x and x != '.']
    n = len(CODE_PARTS)
    if parts[:1] == ['game'] and parts[1:1 + n] == CODE_PARTS: return os.path.join(CODE, *parts[1 + n:])
    if parts[:1] == ['game']: return os.path.join(STATE, *parts[1:])
    if WINDOWS: return os.path.join(ROOT, *parts)
    return p   # this computer's own path too: own_copy() and for_write() keep its files as they are

def _rooted(p):
    """a cabinet's absolute path (/tmp/x) on Windows, where it has no drive: Python 3.13 on no longer calls it absolute
    there (os.path.isabs), and its abspath puts the drive of the working folder before it"""
    return WINDOWS and isinstance(p, _text) and p[:1] in ('/', '\\') and p[1:2] not in ('/', '\\')

def _abs(p):
    """an absolute path; with the set as one file, a relative one from the game's working folder (CWD). A cabinet's
    absolute path stays one (\\tmp\\x), as Python 2 has it: open() and the rest take it to where it is here"""
    if _rooted(p): return os.path.normpath(p)
    if SET is None: return _abspath(p)
    return os.path.normpath(p if os.path.isabs(p) else os.path.join(CWD[0], p))

def inside(p, folder):
    k, f = _key(p), _key(folder)
    return k == f or k.startswith(f + os.sep)

def own_copy(a):
    """Linux, macOS: where the game's own copy of this computer's file a is (below ROOT); None for a path of
    the state folder, which is the game's already, and for os.devnull, which keeps nothing"""
    if WINDOWS or inside(a, STATE) or _key(a) == _key(os.devnull): return None
    return os.path.join(ROOT, *[x for x in os.path.normpath(a).split(os.sep) if x])

def code_part(p):
    """the part of an absolute path below the code folder: None when it is not there, '' for the folder"""
    k, c = _key(p), _key(CODE)
    if k == c: return ''
    if k.startswith(c + os.sep): return os.path.normpath(p)[len(os.path.normpath(CODE)) + 1:]
    return None

def game_part(p):
    """the part of an absolute path below the set's game folder: None when it is not there, '' for the folder"""
    k, g = _key(p), _key(GAME)
    if k == g: return ''
    if k.startswith(g + os.sep): return os.path.normpath(p)[len(os.path.normpath(GAME)) + 1:]
    return None

def where(p):
    """(the path, the overlay's path when it is in the code folder, else None)"""
    if not isinstance(p, _text): return p, None
    a = _abs(cabinet(p))
    rel = code_part(a)
    if rel is None and _key(STATE) != _key(GAME):
        g = game_part(a)    # beside the code folder (../local_config): the cabinet's /game, the state folder
        if g is not None:
            mine = os.path.join(STATE, g) if g else STATE
            if any(inside(a, f) for f in SHARED): return a, mine   # the game's code beside it: as the code folder's
            a = mine
    return a, (os.path.join(OVERLAY, rel) if rel else (OVERLAY if rel == '' else None))

def of_set(p):
    """a path of the set's code: the code folder's, or a folder's of VPMU_PROC_IMPORT"""
    return code_part(p) is not None or any(inside(p, f) for f in SHARED)

def for_read(p):
    a, o = where(p)
    if o is None: o = own_copy(a)
    return o if o is not None and _lexists(o) else a

def for_write(p, keep=False):
    """the path a write goes to; keep copies a code file there first (an append, r+), so the write adds to it"""
    a, o = where(p)
    if o is None:
        mine = own_copy(a)
        if mine is not None:
            # this computer's file: the game's own copy takes the write
            if keep and not _lexists(mine) and _isfile(a): _makedirs_for(mine); shutil.copy2(a, mine)
            a = mine
        # the cabinet's own folders (/sbin, /etc...) are there on any cabinet; /game's are the game's to make
        if _key(a).startswith(_key(ROOT) + os.sep) and not _isdir(os.path.dirname(a)): _makedirs(os.path.dirname(a))
        return a
    d = os.path.dirname(o)
    if not _isdir(d): _makedirs(d)
    if keep and not _lexists(o):
        i = SET.entry(a) if SET is not None else None
        if i is not None:
            out = _open(o, 'wb')
            try:
                out.write(SET.read(i))
            finally:
                out.close()
        elif _isfile(a):
            shutil.copy2(a, o)
    return o

class _func(object):
    """A function the host puts in place of one of Python's own. Like Python's own (built in), it is not made a
    method when a class keeps it: tempfile's file wrapper keeps os.unlink so on Linux and macOS"""
    def __init__(self, f):
        self._f = f
        self.__name__ = getattr(f, '__name__', 'function')
        self.__doc__ = getattr(f, '__doc__', None)
    def __call__(self, *a, **k):
        return self._f(*a, **k)
    def __repr__(self):
        return '<VPMU host %s>' % self.__name__

def _makedirs_for(path):
    d = os.path.dirname(path)
    if not _isdir(d): _makedirs(d)

def writes(mode):
    return any(c in mode for c in 'wax+')

def set_read(path, mode, text_io, k):
    """a file of the set's zip, open to read; None for any other file"""
    traced('read', path)
    if WINDOWS and path == MEMINFO: return io.TextIOWrapper(io.BytesIO(meminfo())) if text_io else io.BytesIO(meminfo())
    if SET is None: return None
    i = SET.entry(path)
    if i is not None: return set_file(i, path, mode, text_io, k)
    if not SET.isdir(path): traced('missing', path)
    return None

def opened(f, text_io):
    def g(name, mode='r', *a, **k):
        if not isinstance(name, _text): return f(name, mode, *a, **k)
        if writes(mode): return f(for_write(name, keep=('a' in mode or '+' in mode) and 'w' not in mode), mode, *a, **k)
        path = for_read(name)
        got = set_read(path, mode, text_io, k)
        return got if got is not None else f(path, mode, *a, **k)
    g.__name__ = getattr(f, '__name__', 'open')
    return _func(g)

_write_flags = os.O_WRONLY | os.O_RDWR | os.O_APPEND | os.O_CREAT | os.O_TRUNC
def os_open(name, flags, *a, **k):
    if flags & _write_flags: return _os_open(for_write(name, keep=not (flags & os.O_TRUNC)), flags, *a, **k)
    path = for_read(name)
    traced('read', path)
    i = SET.entry(path) if SET is not None else None
    if i is None: return _os_open(path, flags, *a, **k)
    # a descriptor for a file of the zip: its bytes in a temporary file that goes when it is closed
    import tempfile
    fd, tmp = tempfile.mkstemp(prefix='vpmu-set-')
    try:
        os.write(fd, SET.read(i))
    finally:
        os.close(fd)
    note('a descriptor for %s: a temporary copy' % path)
    fd = _os_open(tmp, os.O_RDONLY | getattr(os, 'O_BINARY', 0) | getattr(os, 'O_TEMPORARY', 0))
    if not WINDOWS: _remove(tmp)
    return fd

def stat_of(f):
    """stat, lstat: a file or folder of the set's zip as a read-only file system has it"""
    def g(p, *a, **k):
        if not isinstance(p, _text): return f(p, *a, **k)
        r = for_read(p)
        s = SET.stat(r) if SET is not None else None
        return s if s is not None else f(r, *a, **k)
    g.__name__ = getattr(f, '__name__', 'stat')
    return _func(g)

def access(p, mode):
    r = for_read(p)
    if SET is not None and (SET.entry(r) is not None or SET.isdir(r)): return True   # what it writes goes elsewhere
    return _access(r, mode)

def reading(f):
    def g(p, *a, **k):
        return f(for_read(p), *a, **k)
    g.__name__ = getattr(f, '__name__', 'read')
    return _func(g)

def writing(f):
    def g(p, *a, **k):
        return f(for_write(p), *a, **k)
    g.__name__ = getattr(f, '__name__', 'write')
    return _func(g)

def isdir(p):
    a, o = where(p)
    return _isdir(a) or (SET is not None and SET.isdir(a)) or (o is not None and _isdir(o))

def listdir(p):
    a, o = where(p)
    names = []
    in_set = SET is not None and SET.isdir(a)
    if _isdir(a): names = list(_listdir(a))
    elif in_set:
        names = SET.names(a)
        if PY2 and isinstance(p, str):
            names = [n.encode(sys.getfilesystemencoding()) if isinstance(n, unicode) else n for n in names]
    if o is not None and _isdir(o):
        have = set(_key(n) for n in names)
        names += [n for n in _listdir(o) if _key(n) not in have]
    if not names and not in_set and not _isdir(a) and not (o is not None and _isdir(o)): return _listdir(a)   # its error
    return names

HELD = 2.0      # s: how long a save waits for another program
BUSY = 5, 32, 183   # Windows' errors for that: 32 it is in use; 5 it is mapped into memory; 5 or 183 it is deleted, but its
                    # name stays taken until the other program closes it (on network drives, and Windows' older way)
_clock, _sleep = getattr(time, 'perf_counter', None) or time.clock, time.sleep
_waited = {}    # the files waited for: True when that was in vain, they are not waited for again until they are free

def when_free(f, *paths):
    """f(*paths), a rename or remove of files the game saves (the state folder). While another program has such a file
    open (a virus scanner, a backup), Windows refuses it (BUSY). On the cabinet's Linux that cannot happen, so the game
    has no answer to it and stops. It is tried again until the file is free, for up to HELD seconds; then the error is
    the game's. Every other error is, at once, and so is one about a folder"""
    began = None
    while True:
        try:
            got = f(*paths)
            break
        except EnvironmentError as e:
            if getattr(e, 'winerror', None) not in BUSY or _waited.get(paths): raise
            if not all(isinstance(p, _text) and inside(p, STATE) and not _isdir(p) for p in paths): raise
            now = _clock()
            if began is None: began = now
            if now - began > HELD:
                _waited[paths] = True
                note('%s: another program still has it open after %.1f s, the game gets the error'
                     % (_named(paths), now - began))
                raise
        _sleep(0.01)
    if _waited.get(paths): _waited[paths] = False
    elif began is not None and paths not in _waited:
        _waited[paths] = False
        note('%s: another program had it open, the game waited %.0f ms' % (_named(paths), (_clock() - began) * 1000))
    return got

def _named(paths):
    """the files' names for the log, in ASCII, which it takes on any computer"""
    return ' -> '.join(repr(os.path.basename(p)) for p in paths).encode('ascii', 'backslashreplace').decode('ascii')

def remove(p):
    a, o = where(p)
    if o is None: o = own_copy(a)
    if o is None: return when_free(_remove, a)
    if _lexists(o): return when_free(_remove, o)
    note('kept %s: the set is not changed' % a)

def _rename_onto(s, d):
    if WINDOWS and _lexists(d) and _key(s) != _key(d): _remove(d)   # POSIX rename replaces; Windows' does not
    _rename(s, d)

def rename(src, dst):
    s = for_read(src)
    d = for_write(dst)
    if (of_set(s) and not of_set(d)) or own_copy(s) is not None:
        shutil.copy2(s, d)    # a file of the set or of this computer: copied, the original kept as it is
        return
    when_free(_rename_onto, s, d)

def touching(f):
    """chmod, utime: on the game's own copy; a file of the set is left as it is"""
    def g(p, *a, **k):
        a_, o = where(p)
        if o is None: o = own_copy(a_)
        if o is None: return f(a_, *a, **k)
        if _lexists(o): return f(o, *a, **k)
    g.__name__ = getattr(f, '__name__', 'touch')
    return _func(g)

def chdir(p):
    """into a code folder: the set's folder (reads find the game's own copies first); else as it is"""
    a, o = where(p)
    in_overlay = o is not None and _isdir(o)
    if SET is not None and (SET.isdir(a) or in_overlay):
        CWD[0] = a      # a folder of the zip: the game's working folder; the process's stays where it is
        return
    if not _isdir(a) and in_overlay: a = o     # a folder only the game made
    _chdir(a)
    if SET is not None: CWD[0] = _getcwd()

def getcwd():
    return CWD[0]
_chdir = os.chdir

def path_test(name, f):
    """os.path's tests (exists, isfile, getsize...): a file or folder of the set's zip answers as a file system would"""
    def g(p, *a, **k):
        if not isinstance(p, _text): return f(p, *a, **k)
        r = for_read(p)
        s = SET.stat(r) if SET is not None else None
        if s is None: return f(r, *a, **k)
        if name in ('exists', 'lexists'): return True
        if name == 'isfile': return SET.entry(r) is not None
        if name == 'islink': return False
        return getattr(s, 'st_' + name[3:])
    g.__name__ = name
    return _func(g)

builtins.open = opened(_open, not PY2)
io.open = opened(_io_open, True)
os.open = _func(os_open)
for name in ('stat', 'lstat'):
    if hasattr(os, name): setattr(os, name, stat_of(getattr(os, name)))
os.access = _func(access)
if hasattr(os, 'readlink'): os.readlink = reading(os.readlink)
if PY2:
    _file = builtins.file

    class _either(object):
        """a method of file: bound, file's own; called as file.close(f), f's own, so a file of the set takes it too"""
        def __init__(self, name):
            self.name = name
        def __get__(self, obj, cls=None):
            real = getattr(_file, self.name)
            if obj is not None: return real.__get__(obj, cls)
            def unbound(f, *a, **k):
                if isinstance(f, SetFile) or not isinstance(f, _file): return getattr(f, self.name)(*a, **k)
                return real(f, *a, **k)
            unbound.__name__ = self.name
            return unbound

    class _any_file(type):
        """isinstance(f, file), issubclass(t, file): as Python's own file has them (open() gives Python's files)"""
        def __instancecheck__(cls, obj): return isinstance(obj, _file)
        def __subclasscheck__(cls, sub): return issubclass(sub, _file)

    class file(_file):
        """Python 2's file(), on the paths as open() has them (a file of the set's zip comes as open() gives it)"""
        __metaclass__ = _any_file
        def __new__(cls, name, mode='r', *a, **k):
            if isinstance(name, _text) and not writes(mode):
                got = set_read(for_read(name), mode, False, {})
                if got is not None: return got
            return _file.__new__(cls, name, mode, *a, **k)
        def __init__(self, name, mode='r', *a, **k):
            if isinstance(name, _text):
                name = (for_write(name, keep=('a' in mode or '+' in mode) and 'w' not in mode) if writes(mode)
                        else for_read(name))
            _file.__init__(self, name, mode, *a, **k)
    for _m in ('close', 'read', 'readline', 'readlines', 'xreadlines', 'write', 'writelines', 'seek', 'tell', 'flush',
               'truncate', 'fileno', 'isatty', 'next'):
        setattr(file, _m, _either(_m))

    class SetFile(file):
        """a file of the set's zip, open to read, as Python 2's open() gives a file: a file (isinstance), its bytes
        read from memory"""
        @classmethod
        def make(cls, data, name, mode):
            f = _file.__new__(cls)
            f._b, f._name, f._mode = io.BytesIO(data), name, mode
            return f
        def __init__(self, *a, **k):
            pass        # file(name) that gave one of these: nothing to open
        name = property(lambda self: self._name)
        mode = property(lambda self: self._mode)
        closed = property(lambda self: self._b.closed)
        encoding = newlines = None
        def read(self, n=-1): return self._b.read(n if n is not None and n >= 0 else -1)
        def readline(self, n=-1): return self._b.readline(n if n is not None and n >= 0 else -1)
        def readlines(self, hint=-1): return self._b.readlines(hint) if hint and hint > 0 else self._b.readlines()
        def xreadlines(self): return self
        def __iter__(self): return self
        def next(self):
            line = self._b.readline()
            if not line: raise StopIteration
            return line
        def seek(self, at, whence=0): self._b.seek(at, whence)
        def tell(self): return self._b.tell()
        def close(self): self._b.close()
        def flush(self): pass
        def isatty(self): return False
        def fileno(self): raise IOError(errno.EBADF, 'a file of the set has no descriptor', self._name)
        def write(self, s): raise IOError(errno.EBADF, 'Bad file descriptor', self._name)
        writelines = truncate = write
        def __enter__(self): return self
        def __exit__(self, *a): self.close()
        def __repr__(self): return "<open file '%s', mode '%s' in the set's zip>" % (self._name, self._mode)
    builtins.file = file
for name in ('mkdir', 'makedirs', 'rmdir', 'removedirs'):
    if hasattr(os, name): setattr(os, name, writing(getattr(os, name)))
for name in ('chmod', 'utime'):
    if hasattr(os, name): setattr(os, name, touching(getattr(os, name)))
os.remove = os.unlink = _func(remove)
os.rename = os.renames = _func(rename)
if hasattr(os, 'replace'): os.replace = os.rename
os.listdir = _func(listdir)
os.chdir = _func(chdir)
for name in ('exists', 'lexists', 'isfile', 'islink', 'getsize', 'getmtime', 'getatime', 'getctime'):
    setattr(os.path, name, path_test(name, getattr(os.path, name)))
os.path.isdir = _func(isdir)
if SET is not None:     # the working folder may be a folder of the zip: the game's, not the process's
    os.getcwd = getcwd
    if PY2: os.getcwdu = lambda: unicode(CWD[0])
    else: os.getcwdb = lambda: os.fsencode(CWD[0])
    os.path.abspath = os.path.realpath = _func(_abs)


# --- the game's modules from the set's zip (a path hook for its folders: PEP 302, as Python 2 has it)
def _magic():
    try:
        import importlib.util
        return importlib.util.MAGIC_NUMBER
    except (ImportError, AttributeError):
        import imp
        return imp.get_magic()

class SetImporter(object):
    def __init__(self, path):
        if SET is None or not isinstance(path, _text) or not SET.isdir(_abs(path)): raise ImportError(path)
        self.path = _abs(path)

    def _find(self, fullname):
        stem = os.path.join(self.path, fullname.rpartition('.')[2])
        if SET.isdir(stem):
            init = os.path.join(stem, '__init__')
            if SET.entry(init + '.py') is not None or SET.entry(init + '.pyc') is not None: return init, True
        if SET.entry(stem + '.py') is not None or SET.entry(stem + '.pyc') is not None: return stem, False
        return None, False

    def find_module(self, fullname, path=None):
        return self if self._find(fullname)[0] else None

    # Python 3.4 on: the import system asks for the module's spec (3.12 for nothing else), then runs exec_module
    def find_spec(self, fullname, target=None):
        stem, package = self._find(fullname)
        if stem is None: return None
        import importlib.util
        origin = stem + ('.py' if SET.entry(stem + '.py') is not None else '.pyc')
        spec = importlib.util.spec_from_loader(fullname, self, origin=origin, is_package=package)
        if package: spec.submodule_search_locations = [os.path.dirname(stem)]
        spec.has_location = True
        return spec

    def create_module(self, spec):
        return None     # Python makes the module

    def exec_module(self, mod):
        stem, package = self._find(mod.__name__)
        if stem is None: raise ImportError(mod.__name__)
        code, filename = self._code(stem)
        mod.__file__ = filename
        exec(code, mod.__dict__)
        traced('import', filename)

    def _code(self, stem):
        source = SET.entry(stem + '.py')      # the source when the set has it, as Python takes a newer .py
        if source is not None:
            filename = stem + '.py'
            return compile(SET.read(source).replace(b'\r\n', b'\n'), filename, 'exec', 0, True), filename
        filename = stem + '.pyc'
        data = SET.read(SET.entry(filename))
        if data[:4] != _magic(): raise ImportError("%s is not this Python's .pyc" % filename)
        return marshal.loads(data[8 if PY2 else (16 if sys.version_info >= (3, 7) else 12):]), filename

    def get_data(self, path):
        i = SET.entry(_abs(path))
        if i is None: raise IOError(errno.ENOENT, 'not in the set', path)
        return SET.read(i)

    def get_source(self, fullname):
        stem = self._find(fullname)[0]
        i = SET.entry(stem + '.py') if stem else None
        return SET.read(i).replace(b'\r\n', b'\n') if i is not None else None

    def is_package(self, fullname):
        return self._find(fullname)[1]

    def load_module(self, fullname):
        stem, package = self._find(fullname)
        if stem is None: raise ImportError(fullname)
        code, filename = self._code(stem)
        mod = sys.modules.get(fullname)
        new = mod is None
        if new: mod = sys.modules[fullname] = types.ModuleType(fullname)
        mod.__file__, mod.__loader__ = filename, self
        if package: mod.__path__ = [os.path.dirname(stem)]
        try:
            exec(code, mod.__dict__)
        except BaseException:
            if new: sys.modules.pop(fullname, None)
            raise
        traced('import', filename)
        return sys.modules[fullname]


# --- SDL's file loaders (PySDL2's): a file of the set's zip goes to SDL where it lies, through SDL_RWFromConstMem
def sdl_loaders():
    import ctypes
    try:
        import sdl2
        from sdl2 import rwops
    except Exception as e:
        note("SDL's loaders are as PySDL2 has them (%s)" % e)
        return
    keep = []     # a compressed file's bytes, for as long as SDL may read them

    def set_rw(name, streamed=False):
        """an SDL_RWops over a file of the set's zip; None for any other file. streamed: SDL reads it as it plays
        (music, a font), so it is read ahead into memory first"""
        if not isinstance(name, (bytes, _text)): return None
        path = for_read(name.decode('utf-8') if not PY2 and isinstance(name, bytes) else name)
        traced('sdl', path)
        i = SET.entry(path) if SET is not None else None
        if i is None: return None
        at = SET.address(i)
        if at is None:
            buf = ctypes.create_string_buffer(SET.read(i), i.file_size)
            keep.append(buf)
            at = ctypes.addressof(buf)
        elif streamed:
            SET.prefetch(i)
        return rwops.SDL_RWFromConstMem(at, i.file_size)

    def here(name):
        """the set unpacked (Linux, or a folder of the user's own): a file's path here for SDL's own loader, a cabinet
        path (/game/...) as the set's or the state folder's, as open() has it (a game's default font:
        /game/RickAndMorty/assets/fonts/...). The set as one file, or any other name: as it is"""
        if SET is not None or not isinstance(name, (bytes, _text)): return name
        raw = isinstance(name, bytes)
        p = for_read(name.decode('utf-8') if raw and not PY2 else name)
        return p.encode('utf-8') if raw and not isinstance(p, bytes) else p

    def via(real, load_rw, streamed=False):
        def f(name, *a):
            rw = set_rw(name, streamed)
            return load_rw(rw, *a) if rw is not None else real(here(name), *a)
        f.__name__ = getattr(real, '__name__', 'load')
        return f

    real_from_file = rwops.SDL_RWFromFile
    def from_file(name, mode):
        m = mode if isinstance(mode, bytes) else str(mode).encode('ascii')
        if b'r' in m and b'+' not in m:
            rw = set_rw(name)
            if rw is not None: return rw
            name = here(name)
        return real_from_file(name, mode)
    rwops.SDL_RWFromFile = sdl2.SDL_RWFromFile = from_file
    done = ['SDL_RWFromFile']
    try:
        from sdl2 import sdlimage as img
        by_pillow = {}     # the files SDL_image gave nothing for: whether Pillow reads them

        def grey(name):
            """a greyscale picture that SDL_image gave nothing for, as a new surface; None for any other file, and the
            game then has SDL_image's own answer. SDL_image 2.6, which a Linux set has, takes no greyscale PNG; the
            game's Pillow does. As SDL_image has a colour picture: 24 bits a pixel, 32 with transparency"""
            if not isinstance(name, (bytes, _text)): return None
            path = for_read(name.decode('utf-8') if not PY2 and isinstance(name, bytes) else name)
            i = SET.entry(path) if SET is not None else None
            if not by_pillow.get(path, True) or (i is None and not _isfile(path)): return None
            s = None
            try:
                from PIL import Image
                f = io.BytesIO(SET.read(i)) if i is not None else _open(path, 'rb')
                try:
                    p = Image.open(f)
                    if p.mode not in ('1', 'L', 'LA'): raise ValueError('its kind is %s' % p.mode)
                    n = 4 if p.mode == 'LA' or 'transparency' in p.info else 3
                    (w, h), dots = p.size, p.convert('RGBA' if n == 4 else 'RGB').tobytes()
                finally:
                    f.close()
                s = sdl2.SDL_CreateRGBSurface(0, w, h, 8 * n, 0xff, 0xff00, 0xff0000, 0xff000000 if n == 4 else 0)
                for y in range(h):     # a surface's lines may be longer than the picture's
                    ctypes.memmove(s.contents.pixels + y * s.contents.pitch, dots[y * w * n:(y + 1) * w * n], w * n)
            except Exception as e:
                if s: sdl2.SDL_FreeSurface(s)
                s = None
                note('%s: no picture that SDL_image or Pillow reads (%s)' % (path, e))
            if s and path not in by_pillow: note('%s: a greyscale picture, read by Pillow' % path)
            by_pillow[path] = bool(s)
            return s

        load = via(img.IMG_Load, lambda rw: img.IMG_Load_RW(rw, 1))
        def load_picture(name):
            s = load(name)
            return s if s else grey(name) or s
        img.IMG_Load = load_picture
        real_texture = img.IMG_LoadTexture
        def load_texture(renderer, name):
            rw = set_rw(name)
            t = img.IMG_LoadTexture_RW(renderer, rw, 1) if rw is not None else real_texture(renderer, here(name))
            s = None if t else grey(name)
            if not s: return t
            t = sdl2.SDL_CreateTextureFromSurface(renderer, s)
            sdl2.SDL_FreeSurface(s)
            return t
        img.IMG_LoadTexture = load_texture
        done += ['IMG_Load', 'IMG_LoadTexture']
    except Exception as e:
        note('SDL_image as it is (%s)' % e)
    try:
        from sdl2 import sdlmixer as mix
        mix.SDL_RWFromFile = from_file      # PySDL2's Mix_LoadWAV: SDL_RWFromFile, then Mix_LoadWAV_RW
        music_rw = mix.dll._dll['Mix_LoadMUS_RW']   # (src, freesrc), as SDL_mixer has it: PySDL2 0.9.5 has no freesrc
        music_rw.argtypes = [ctypes.POINTER(rwops.SDL_RWops), ctypes.c_int]
        music_rw.restype = ctypes.POINTER(mix.Mix_Music)
        mix.Mix_LoadMUS = via(mix.Mix_LoadMUS, lambda rw: music_rw(rw, 1), True)
        done += ['Mix_LoadWAV', 'Mix_LoadMUS']
        sound_out(u'SDL2.dll', 0)
        try:
            own_mixer(mix)
        except Exception as e:
            note("the game's volume buttons do nothing (%s)" % e)
    except Exception as e:
        note('SDL_mixer as it is (%s)' % e)
    try:
        from sdl2 import sdlttf as ttf
        ttf.TTF_OpenFont = via(ttf.TTF_OpenFont, lambda rw, size: ttf.TTF_OpenFontRW(rw, 1, size), True)
        ttf.TTF_OpenFontIndex = via(ttf.TTF_OpenFontIndex,
                                    lambda rw, size, index: ttf.TTF_OpenFontIndexRW(rw, 1, size, index), True)
        done += ['TTF_OpenFont', 'TTF_OpenFontIndex']
    except Exception as e:
        note('SDL_ttf as it is (%s)' % e)
    if SET is not None: note("SDL's loaders read the set's files from its zip: " + ', '.join(done))
    else: note("SDL's loaders take cabinet paths as the set's folder has them: " + ', '.join(done))


# --- pygame's sounds and music: its own SDL opens a path itself, so a file of the set's zip goes to it as open() gives
#     it; and a WAV its SDL 1.2 has no reader for (24-bit, 32-bit float: 40 of Rick and Morty's) goes to it as 16-bit
def wav_as_16_bit(data):
    """a WAV file's bytes as 16-bit PCM when it is 24-bit PCM or 32-bit float; None for any other file"""
    if data[:4] != b'RIFF' or data[8:12] != b'WAVE': return None
    at, fmt = 12, None
    while at + 8 <= len(data):
        name, n = struct.unpack('<4sI', data[at:at + 8])
        if name == b'fmt ' and n >= 16:
            fmt = struct.unpack('<HHIIHH', data[at + 8:at + 24])
            if fmt[0] == 0xFFFE and n >= 26: fmt = struct.unpack('<H', data[at + 32:at + 34]) + fmt[1:]   # extensible
            if (fmt[0], fmt[5]) not in ((1, 24), (3, 32)): return None
        elif name == b'data' and fmt:
            pcm = data[at + 8:at + 8 + n]
            if fmt[5] == 24:
                pcm = pcm[:len(pcm) // 3 * 3]
                out = bytearray(len(pcm) // 3 * 2)
                out[0::2], out[1::2] = pcm[1::3], pcm[2::3]
                out = bytes(out)
            else:
                import array
                a = array.array('f', pcm[:len(pcm) // 4 * 4])
                scale = 32767.0 / max([1.0] + ([max(a), -min(a)] if a else []))
                a = array.array('h', [int(x * scale) for x in a])
                out = a.tobytes() if hasattr(a, 'tobytes') else a.tostring()
            align = fmt[1] * 2
            return (struct.pack('<4sI4s4sIHHIIHH4sI', b'RIFF', 36 + len(out), b'WAVE', b'fmt ', 16, 1, fmt[1], fmt[2],
                                fmt[2] * align, align, 16, b'data', len(out)) + out)
        at += 8 + n + (n & 1)
    return None

def sound_out(module, dsound):
    """what this library plays, for PinMAME's sound (VPMU_PROC_SOUND: the ring; ftd2xx.dll beside this file has the
    device, ../proc_sound_out.h), not for this computer's default sound device: before the library opens one"""
    ring = os.environ.get('VPMU_PROC_SOUND')
    if not WINDOWS or not ring: return
    try:
        import ctypes
        call = ctypes.CDLL(os.path.join(os.path.dirname(_abspath(__file__)), 'ftd2xx.dll')).vpmu_sound_into_ring
        call.argtypes = [ctypes.c_char_p, ctypes.c_wchar_p, ctypes.c_int, ctypes.c_wchar_p]
        ok = call(ring.encode('ascii'), module, dsound, os.path.join(STATE, 'vpmu', 'sound.log'))
        note("%s plays %s" % (module, "into PinMAME's sound" if ok else "on this computer's sound out"))
    except Exception as e:
        note("%s plays on this computer's sound out (%s)" % (module, e))

_mixer = []      # VPMU's library that has the volume of the game's own mixer (own_mixer)

def own_mixer(mix):
    """A game that plays its sounds itself, with SDL's mixer: the volume it sets (master_volume) scales what the mixer
    has mixed, in VPMU's library beside this file (host_volume.cpp), for as long as the mixer is open"""
    import ctypes
    lib = ctypes.CDLL(os.path.join(os.path.dirname(_abspath(__file__)), 'ftd2xx.dll' if WINDOWS else 'libvpmu_video.so'))
    lib.vpmu_mix_volume.argtypes, lib.vpmu_mix_volume.restype = [ctypes.c_double], None
    gain, opened = ctypes.cast(lib.vpmu_mix_gain, mix.mix_func), mix.Mix_OpenAudio
    def open_audio(*a):
        r = opened(*a)
        if r == 0:
            rate, kind, channels = ctypes.c_int(), ctypes.c_uint16(), ctypes.c_int()
            mix.Mix_QuerySpec(ctypes.byref(rate), ctypes.byref(kind), ctypes.byref(channels))
            if lib.vpmu_mix_format(kind.value, channels.value): mix.Mix_SetPostMix(gain, None)
            else: note("the game's mixer: no volume for samples of SDL's kind 0x%x" % kind.value)
        return r
    mix.Mix_OpenAudio = open_audio
    _mixer[:] = [lib]

def pygame_sounds():
    sound_out(u'SDL.dll', 1)
    mixer = sys.modules.get('pygame.mixer')
    if mixer is None: return note("pygame has no mixer: its sounds stay as they are")

    def inside(name, sound=False):
        """the file open to read when it is one of the set's zip, or a sound to give as 16-bit; None for any other, and
        for what is no path"""
        if not isinstance(name, (bytes, _text)): return None
        path = for_read(name)
        traced('pygame', path)
        zipped = SET is not None and SET.entry(path) is not None
        if sound and str(name).lower().endswith('.wav') and (zipped or _isfile(path)):
            f = builtins.open(name, 'rb')
            try:
                data = f.read()
            finally:
                f.close()
            other = wav_as_16_bit(data)
            if other: return io.BytesIO(other)
            return io.BytesIO(data) if zipped else None
        return builtins.open(name, 'rb') if zipped else None

    real = mixer.Sound
    class Sound(real):
        def __init__(self, *a, **k):
            f = inside(a[0] if len(a) == 1 and not k else k.get('file') if not a else None, True)
            if f is not None: real.__init__(self, file=f)
            else: real.__init__(self, *a, **k)
    mixer.Sound = Sound
    done = ['Sound']
    music = sys.modules.get('pygame.mixer_music')
    if music is not None:
        load, playing = music.load, []
        def load_music(name, *a):
            f = inside(name)
            if f is None: return load(name, *a)
            if PY2: f = io.BytesIO(f.read())   # pygame takes a file of Python 2's by its C file, which one of the set has not
            load(f, *a)
            playing[:] = [f]     # SDL_mixer reads it as it plays
        music.load = load_music
        done.append('music.load')
    if SET is not None: note("pygame's mixer reads the set's files from its zip: " + ', '.join(done))


def set_bytes(name):
    """a file of the set's zip as bytes in memory, for a C library that takes a Python file (pygame's loaders); None for
    what is no path and for any other file"""
    if SET is None or not isinstance(name, (bytes, _text)): return None
    path = for_read(name)
    i = SET.entry(path)
    if i is None: return None
    traced('read', path)
    return io.BytesIO(SET.read(i))

def pygame_files():
    """pygame's image and font loaders: a file of the set from its zip, any other where it is (cabinet paths and
    paths relative to the code folder as open() has them)"""
    import pygame
    done = []
    image = sys.modules.get('pygame.image')
    if image is not None:
        load = image.load
        def load_image(name, namehint=''):
            f = set_bytes(name)
            if f is not None: return load(f, namehint or os.path.basename(name))
            return load(for_read(name) if isinstance(name, _text) else name, namehint) if namehint else \
                load(for_read(name) if isinstance(name, _text) else name)
        image.load = load_image
        if getattr(image, 'load_extended', None) is load: image.load_extended = load_image
        done.append('image.load')
    font = sys.modules.get('pygame.font')
    if font is not None and hasattr(font, 'Font'):
        real = font.Font
        class Font(real):
            def __init__(self, name, size, *a, **k):
                f = set_bytes(name)
                if f is not None: name = f
                elif isinstance(name, _text): name = for_read(name)
                real.__init__(self, name, size, *a, **k)
        font.Font = Font
        done.append('font.Font')
    if SET is not None and done: note("pygame's loaders read the set's files from its zip: " + ', '.join(done))


def pygame_windows():
    """A game that draws its window with pygame (SDL 1.2): it draws off screen (SDL's dummy video driver, which the
    game's start sets), at 32 bits, and each frame goes to the library's block (VPMU_PROC_FRAMES) as the game shows it"""
    import pygame, ctypes
    display = pygame.display
    _set_mode, _update, _flip, _wm_info = display.set_mode, display.update, display.flip, display.get_wm_info
    blocks = _FRAMES[0] if _FRAMES else None
    state = { 'block': None, 'tmp': None, 'warned': False, 'frames': 0 }

    def set_mode(size=(0, 0), flags=0, depth=0, *a, **k):
        flags &= ~(pygame.FULLSCREEN | getattr(pygame, 'OPENGL', 0))
        s = _set_mode(size, flags, 32)
        note("the game's window: %dx%d, %d bits (off screen)" % (s.get_width(), s.get_height(), s.get_bitsize()))
        state['block'] = None
        return s

    def wm_info():
        info = dict(_wm_info())
        info.setdefault('window', 0)    # no window of its own: the calls that place it (user32 on Windows) do nothing
        return info

    def take():
        s = display.get_surface()
        if s is None: return
        w, h = s.get_size()
        b = state['block']
        if b is None or b['slot'] < w * h * 4:
            # the block made for this size, else the first that holds it
            b = next((x for x in blocks if (x['w'], x['h']) == (w, h) and _mapped(x) is not None), None) or \
                next((x for x in blocks if _mapped(x) is not None and x['slot'] >= w * h * 4), None)
            if b is None:
                if not state['warned']: note('no block takes the game\'s %dx%d window' % (w, h))
                state['warned'] = True
                return
            state['block'] = b
            note('the game\'s %dx%d window goes to block %s' % (w, h, b['name']))
        src = s
        if s.get_bitsize() != 32 or s.get_masks()[:3] != (0xff0000, 0xff00, 0xff):
            t = state['tmp']
            if t is None or t.get_size() != (w, h):
                t = state['tmp'] = pygame.Surface((w, h), 0, 32, (0xff0000, 0xff00, 0xff, 0))
            t.blit(s, (0, 0))
            src = t
        pitch = w * 4
        def fill(address):
            src.lock()
            try:
                at, step = src._pixels_address, src.get_pitch()
                if step == pitch: ctypes.memmove(address, at, pitch * h)
                else:
                    for y in range(h): ctypes.memmove(address + y * pitch, at + y * step, pitch)
            finally:
                src.unlock()
            return True
        _put(b, w, h, fill)

    def taken(real):
        def f(*a, **k):
            r = real(*a, **k)
            try:
                take()
            except Exception:
                if state['frames'] < 5: note('a frame not taken:\n' + traceback.format_exc())
                state['frames'] += 1
            return r
        f.__name__ = real.__name__
        return f

    # a surface made with no depth takes the window's, or with none open the desktop's: 32 bits on the cabinet, 8
    # with the dummy driver
    base = pygame.Surface
    class Surface(base):
        def __init__(self, size, flags=0, *a, **k):
            if not a and 'depth' not in k and 'masks' not in k and display.get_surface() is None:
                a = (32,)
            base.__init__(self, size, flags, *a, **k)
    Surface.__name__, Surface.__module__ = base.__name__, base.__module__
    pygame.Surface = pygame.surface.Surface = Surface

    display.get_wm_info = wm_info
    if not blocks:
        return note("the game's pygame window is not taken: no blocks (VPMU_PROC_FRAMES)")
    display.set_mode = set_mode
    display.update, display.flip = taken(_update), taken(_flip)
    note("the game's pygame window is drawn off screen; its frames go to %s" % ' '.join(x['name'] for x in blocks))


class Hidden(object):
    """A module VPMU's Python carries for another game, hidden from this one: its import fails as if it were not
    there"""
    def __init__(self, name):
        self.name = name
    def find_module(self, name, path=None):
        return self if name == self.name or name.startswith(self.name + '.') else None
    def load_module(self, name):
        raise ImportError('No module named %s' % name)


class AfterImport(object):
    """A module the game imports (most games have no use for it), then what the host does to it, once"""
    def __init__(self, name, *setups):
        self.name, self.setups = name, setups
    def find_module(self, name, path=None):
        if name != self.name: return None
        sys.meta_path.remove(self)
        return self
    def load_module(self, name):
        __import__(name)
        for setup in self.setups:
            try:
                setup()
            except Exception:
                note('%s: %s not set up:\n%s' % (name, setup.__name__, traceback.format_exc()))
        return sys.modules[name]


# --- numpy and sqlite3, on the paths as open() has them
def numpy_files():
    """numpy.fromfile: a file of the set (by its name or open) from its zip; on Windows one open as text (Python 2's
    open(path)) with its own bytes, as the cabinet reads it"""
    np = sys.modules['numpy']
    real = np.fromfile
    def fromfile(file, dtype=float, count=-1, sep='', *a, **k):
        data = None
        if isinstance(file, (bytes, _text)):
            f = set_bytes(file)
            if f is None: return real(for_read(file), dtype, count, sep, *a, **k)
            data = f.read()
        else:
            try:
                file.fileno()
                if WINDOWS and 'b' not in getattr(file, 'mode', 'b') and getattr(file, 'name', None):
                    at = file.tell()
                    g = _open(file.name, 'rb')
                    try:
                        g.seek(at)
                        data = g.read()
                    finally:
                        g.close()
                    file.seek(0, 2)
            except (IOError, OSError, AttributeError, ValueError, io.UnsupportedOperation):
                data = file.read()     # one of the set's, or in memory: no descriptor
        if data is None: return real(file, dtype, count, sep, *a, **k)
        if sep: return np.fromstring(data, dtype=dtype, count=count, sep=sep)
        size = np.dtype(dtype).itemsize
        n = len(data) // size if count is None or count < 0 else min(count, len(data) // size)
        return np.frombuffer(data[:n * size], dtype=dtype).copy()
    np.fromfile = fromfile
    note('numpy.fromfile reads the set\'s files from its zip')

def sqlite_paths():
    """sqlite3.connect: the database where the game's writes go (the state folder; a copy of the set's file the first time)"""
    sqlite3 = sys.modules['sqlite3']
    real = sqlite3.connect
    def connect(database, *a, **k):
        if isinstance(database, _text) and database != ':memory:' and not database.startswith('file:'):
            database = for_write(database, keep=True)
        return real(database, *a, **k)
    sqlite3.connect = connect


# --- ssl with no OpenSSL (Linux, macOS): VPMU's Python there has no _ssl, which would tie the set to this computer's
#     OpenSSL, and a game whose urllib3 imports ssl as it starts (The Big Lebowski's menu, for its internet update:
#     from ssl import CertificateError) would stop there. So ssl stands in: Python's errors and constants, no
#     SSLContext and no SNI (urllib3 takes them as missing), and a connection over SSL fails with ssl.SSLError
def ssl_standin():
    try:
        import _ssl
        return
    except ImportError:
        pass
    import socket
    class SSLError(socket.error): pass
    class SSLZeroReturnError(SSLError): pass
    class SSLWantReadError(SSLError): pass
    class SSLWantWriteError(SSLError): pass
    class SSLSyscallError(SSLError): pass
    class SSLEOFError(SSLError): pass
    class CertificateError(ValueError): pass
    def no_ssl(*a, **k):
        raise SSLError("no SSL here: VPMU's Python has no OpenSSL")
    def match_hostname(cert, hostname):
        raise CertificateError("no SSL here: VPMU's Python has no OpenSSL")
    errors = (SSLError, SSLZeroReturnError, SSLWantReadError, SSLWantWriteError, SSLSyscallError, SSLEOFError, CertificateError)
    m = types.ModuleType('ssl')
    for e in errors:
        e.__module__ = 'ssl'
        setattr(m, e.__name__, e)
    m.__dict__.update(CERT_NONE=0, CERT_OPTIONAL=1, CERT_REQUIRED=2, PROTOCOL_SSLv3=1, PROTOCOL_SSLv23=2, PROTOCOL_TLS=2,
                      PROTOCOL_TLSv1=3, PROTOCOL_TLSv1_1=4, PROTOCOL_TLSv1_2=5, HAS_SNI=False, HAS_ECDH=False,
                      HAS_NPN=False, HAS_ALPN=False, OPENSSL_VERSION='none', OPENSSL_VERSION_INFO=(0, 0, 0, 0, 0),
                      OPENSSL_VERSION_NUMBER=0, socket_error=socket.error, wrap_socket=no_ssl,
                      get_server_certificate=no_ssl, match_hostname=match_hostname)
    m.__doc__ = "VPMU's stand-in for ssl: this Python has no OpenSSL, so nothing connects over SSL"
    sys.modules['ssl'] = m
    note('ssl stands in: this Python has no OpenSSL (_ssl), so a connection over SSL fails with ssl.SSLError')


# --- the cabinet's pywin32 (Windows): a game that knows it runs on Windows calls it for its process's priority, the
#     disk's free space and the drives a USB stick may be on. It changes nothing here and finds no USB stick. With the
#     maker's PinMAME (windows true): what the game takes its window's picture with each frame (Bride of Pinbot 2.0's
#     AlphaNumeric mode): FindWindow(None, 'PINMAME') finds that PinMAME's window (on the cabinet the maker's script
#     names it so), and the device context and bitmap calls are GDI's, as pywin32's are; GetBitmapBits(False) gives the
#     bytes as pywin32 does, each a C char (signed). Linux: that game is one made for Windows and imports the same
#     modules as it starts, but there is no window of that PinMAME (original_display); a game made for Linux (The Big
#     Lebowski) gets none
def win32_standins(windows=False):
    import ctypes
    have = []
    def module(name, **what):
        try:
            __import__(name)
            return
        except ImportError:
            pass
        m = types.ModuleType(name)
        m.__dict__.update(what)
        m.__doc__ = "VPMU's stand-in for pywin32's %s" % name
        sys.modules[name] = m
        have.append(name)
    def free_space(path=None):
        if not WINDOWS:
            st = os.statvfs(STATE)
            return 1, st.f_frsize, st.f_bavail, st.f_blocks
        sectors, size, free, total = ctypes.c_ulong(), ctypes.c_ulong(), ctypes.c_ulong(), ctypes.c_ulong()
        ctypes.windll.kernel32.GetDiskFreeSpaceW(ctypes.c_wchar_p(os.path.splitdrive(STATE)[0] + '\\'), ctypes.byref(sectors),
                                                 ctypes.byref(size), ctypes.byref(free), ctypes.byref(total))
        return sectors.value, size.value, free.value, total.value
    module('win32con', PROCESS_ALL_ACCESS=0x1f0fff, HIGH_PRIORITY_CLASS=0x80, NORMAL_PRIORITY_CLASS=0x20, SRCCOPY=0x00cc0020)
    module('win32api', GetCurrentProcessId=os.getpid, OpenProcess=lambda *a: 0, CloseHandle=lambda *a: None,
           GetLogicalDriveStrings=lambda: '', EnumDisplayMonitors=lambda *a: [])
    if windows:
        gui, ui = window_picture_standins()
        module('win32gui', **gui)
        module('win32ui', **ui)
    elif not WINDOWS:
        class error(Exception): pass
        module('win32gui', FindWindow=lambda *a: 0, GetWindowDC=lambda *a: 0, ReleaseDC=lambda *a: None, error=error)
        module('win32ui', error=error)
    module('win32process', SetPriorityClass=lambda *a: None, HIGH_PRIORITY_CLASS=0x80, NORMAL_PRIORITY_CLASS=0x20)
    module('win32file', GetDiskFreeSpace=free_space, GetDriveType=lambda *a: 3, DRIVE_REMOVABLE=2, DRIVE_FIXED=3)
    if have: note('pywin32 stands in: ' + ', '.join(have))



# --- the window picture calls (win32gui, win32ui) by ctypes, on private copies of user32 and gdi32 (the game's own
#     ctypes calls keep theirs as they are)
def _handle(x):
    import ctypes
    return ctypes.c_void_p(int(x) & 0xffffffffffffffff) if x else None

def window_picture_standins():
    import ctypes
    from ctypes import wintypes as W
    U, G = ctypes.WinDLL('user32'), ctypes.WinDLL('gdi32')
    H, I = ctypes.c_void_p, ctypes.c_int
    for f, args, res in ((U.FindWindowW, [ctypes.c_wchar_p, ctypes.c_wchar_p], H), (U.ReleaseDC, [H, H], I),
                         (G.CreateCompatibleDC, [H], H), (G.CreateCompatibleBitmap, [H, I, I], H), (G.SelectObject, [H, H], H),
                         (G.BitBlt, [H, I, I, I, I, H, I, I, W.DWORD], W.BOOL), (G.DeleteObject, [H], W.BOOL),
                         (G.DeleteDC, [H], W.BOOL), (G.GetObjectW, [H, I, ctypes.c_void_p], I),
                         (G.GetBitmapBits, [H, W.LONG, ctypes.c_void_p], W.LONG)):
        f.argtypes, f.restype = args, res

    class error(Exception):
        pass

    class BITMAP(ctypes.Structure):
        _fields_ = [('bmType', W.LONG), ('bmWidth', W.LONG), ('bmHeight', W.LONG), ('bmWidthBytes', W.LONG),
                    ('bmPlanes', W.WORD), ('bmBitsPixel', W.WORD), ('bmBits', ctypes.c_void_p)]

    G.SetWindowOrgEx.argtypes = [H, I, I, ctypes.c_void_p]
    U.WindowFromDC.argtypes, U.WindowFromDC.restype = [H], H
    U.GetWindowThreadProcessId.argtypes = [H, ctypes.POINTER(W.DWORD)]
    U.IsWindow.argtypes = [H]

    class DC(object):
        """win32ui's PyCDC: a device context, the game's own (from a handle) or one made here. The window DC of the
        maker's PinMAME's window (from the game's own GetWindowDC) starts at the window's client, as the cabinet's
        window, which has no caption or frame, does; DeleteDC puts it back"""
        def __init__(self, hdc, made):
            self.hdc, self.made, self.moved, self.pinmame = hdc, made, False, None
            if not made and hdc and _PINMAME['pid']:
                hwnd = U.WindowFromDC(_handle(hdc))
                owner = W.DWORD()
                if hwnd: U.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
                if hwnd and owner.value == _PINMAME['pid']:
                    self.pinmame = hwnd
                    dx, dy = pinmame_client_at(hwnd)
                    self.moved = bool(G.SetWindowOrgEx(_handle(hdc), -dx, -dy, None))
        def GetSafeHdc(self): return self.hdc or 0
        def CreateCompatibleDC(self, dc=None):
            h = G.CreateCompatibleDC(_handle(self.hdc))
            if not h: raise error('CreateCompatibleDC failed')
            return DC(h, True)
        def SelectObject(self, obj):
            return G.SelectObject(_handle(self.hdc), _handle(obj.GetHandle()))
        def BitBlt(self, dest, size, src, origin, rop):
            if not G.BitBlt(_handle(self.hdc), dest[0], dest[1], size[0], size[1], _handle(src.hdc), origin[0], origin[1], rop):
                # PinMAME's window gone since the game's FindWindow (PinMAME has just ended): nothing copied, as from a
                # window that shows nothing, not an error that stops the game before it sees PinMAME end
                if getattr(src, 'pinmame', None) and not U.IsWindow(_handle(src.pinmame)): return
                raise error('BitBlt failed')
        def DeleteDC(self):
            # one made here goes; the game's own (a window's, from GetWindowDC) is the window's, which ReleaseDC gives
            # back after this
            if self.made and self.hdc: G.DeleteDC(_handle(self.hdc))
            elif self.moved: G.SetWindowOrgEx(_handle(self.hdc), 0, 0, None)
            self.hdc, self.moved, self.pinmame = None, False, None

    class Bitmap(object):
        """win32ui's PyCBitmap"""
        def __init__(self):
            self.h = None
        def CreateCompatibleBitmap(self, dc, width, height):
            self.h = G.CreateCompatibleBitmap(_handle(dc.hdc), width, height)
            if not self.h: raise error('CreateCompatibleBitmap failed')
        def GetHandle(self): return self.h or 0
        def GetBitmapBits(self, as_string=False):
            bm = BITMAP()
            if not self.h or not G.GetObjectW(_handle(self.h), ctypes.sizeof(bm), ctypes.byref(bm)):
                raise error('GetObject failed on bitmap')
            n = bm.bmHeight * bm.bmWidthBytes * bm.bmPlanes
            buf = ctypes.create_string_buffer(n)
            G.GetBitmapBits(_handle(self.h), n, buf)
            return buf.raw if as_string else struct.unpack('%db' % n, buf.raw)

    def find_window(cls, title):
        h = U.FindWindowW(cls, title)
        if not h and title == 'PINMAME': h = pinmame_window()
        return h or 0

    gui = dict(FindWindow=find_window, DeleteObject=lambda h: bool(G.DeleteObject(_handle(h))),
               ReleaseDC=lambda hwnd, hdc: U.ReleaseDC(_handle(hwnd), _handle(hdc)), error=error)
    ui = dict(CreateDCFromHandle=lambda hdc: DC(hdc, False), CreateBitmap=Bitmap, error=error)
    return gui, ui


# --- the maker's PinMAME, which the game's menu runs to play the original game (Bride of Pinbot 2.0's: The Machine:
#     Bride of Pinbot, 1991) on this board, as the cabinet does (VPMU_PROC_STANDINS pinmame). The game's two os.system
#     calls: `START pinmame.ahk`, the maker's script that, for its first seconds, names PinMAME's window PINMAME (the
#     title the game finds it by) and moves it to 0,0 at 256x38, is not run: VPMU does the same to the window, as long
#     as PinMAME runs, but out of sight; `pinmamep.exe ...` runs with the game's own command line, from the player Add a game installed beside
#     VPMU (pinmame\<its CRC>\pinmamep.exe, with VPMU's 32-bit stand-in for the USB chip's library, FTD2XX.dll, which
#     reaches the board by VPMU_PROC_LINK, as the game's pinproc does), in the game's working folder (the state folder's
#     copy of it, with the set's files of that folder and those the command line names), until it ends. Its window is
#     kept out of sight, below the others, shown without being activated, with no taskbar button. The cabinet's
#     settings file for it, mame.ini, is made once there: in a window (not the whole screen), not maximized.
#     VPMU_PROC_MUTE=1 (a headless run): silent
_PINMAME = {'pid': None}
_PINMAME_INI = '# made by VPMU as the cabinet has it: the maker\'s PinMAME in a window, which VPMU places\nwindow 1\nmaximize 0\n'

def _window_api():
    import ctypes
    from ctypes import wintypes as W
    U = ctypes.WinDLL('user32')
    H = W.HANDLE
    U.EnumWindows.argtypes = [ctypes.WINFUNCTYPE(W.BOOL, W.HWND, W.LPARAM), W.LPARAM]
    U.GetWindowThreadProcessId.argtypes, U.GetWindowThreadProcessId.restype = [W.HWND, ctypes.POINTER(W.DWORD)], W.DWORD
    U.IsWindowVisible.argtypes = [W.HWND]
    U.IsIconic.argtypes = [W.HWND]
    U.GetWindow.argtypes, U.GetWindow.restype = [W.HWND, ctypes.c_uint], W.HWND
    U.GetParent.argtypes, U.GetParent.restype = [W.HWND], W.HWND
    U.SetWindowPos.argtypes = [W.HWND, W.HWND, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_uint]
    U.GetWindowRect.argtypes = [W.HWND, ctypes.POINTER(W.RECT)]
    U.GetClientRect.argtypes = [W.HWND, ctypes.POINTER(W.RECT)]
    U.ClientToScreen.argtypes = [W.HWND, ctypes.POINTER(W.POINT)]
    U.GetWindowTextW.argtypes = [W.HWND, ctypes.c_wchar_p, ctypes.c_int]
    U.SetWindowTextW.argtypes = [W.HWND, ctypes.c_wchar_p]
    U.GetClassNameW.argtypes = [W.HWND, ctypes.c_wchar_p, ctypes.c_int]
    U.GetWindowLongW.argtypes, U.GetWindowLongW.restype = [W.HWND, ctypes.c_int], ctypes.c_long
    U.SetWindowLongW.argtypes, U.SetWindowLongW.restype = [W.HWND, ctypes.c_int, ctypes.c_long], ctypes.c_long
    U.ShowWindow.argtypes = [W.HWND, ctypes.c_int]
    U.AdjustWindowRectEx.argtypes = [ctypes.POINTER(W.RECT), W.DWORD, W.BOOL, W.DWORD]
    U.GetWindowPlacement.argtypes = U.SetWindowPlacement.argtypes = [W.HWND, ctypes.c_void_p]
    U.GetSystemMetrics.argtypes = [ctypes.c_int]
    U.GetForegroundWindow.restype = W.HWND
    U.SetForegroundWindow.argtypes = [W.HWND]
    U.WindowFromDC.argtypes, U.WindowFromDC.restype = [H], W.HWND
    U.SetWinEventHook.argtypes = [W.DWORD, W.DWORD, W.HMODULE, ctypes.c_void_p, W.DWORD, W.DWORD, W.DWORD]
    U.SetWinEventHook.restype = H
    U.UnhookWinEvent.argtypes = [H]
    U.MsgWaitForMultipleObjects.argtypes = [W.DWORD, ctypes.c_void_p, W.BOOL, W.DWORD, W.DWORD]
    U.PeekMessageW.argtypes = [ctypes.c_void_p, W.HWND, ctypes.c_uint, ctypes.c_uint, ctypes.c_uint]
    U.TranslateMessage.argtypes = U.DispatchMessageW.argtypes = [ctypes.c_void_p]
    U.IsWindow.argtypes = [W.HWND]
    U.MonitorFromWindow.argtypes, U.MonitorFromWindow.restype = [W.HWND, W.DWORD], H
    U.GetMonitorInfoW.argtypes = [H, ctypes.c_void_p]
    return U, W

def pinmame_windows(pid):
    """the top-level windows of the program pid, shown ones"""
    import ctypes
    U, W = _window_api()
    found = []
    def each(hwnd, _):
        owner = W.DWORD()
        U.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
        if owner.value == pid and U.IsWindowVisible(hwnd) and not U.GetWindow(hwnd, 4): found.append(hwnd)   # 4: GW_OWNER
        return True
    U.EnumWindows(ctypes.WINFUNCTYPE(W.BOOL, W.HWND, W.LPARAM)(each), 0)
    return found

def pinmame_window():
    pid = _PINMAME['pid']
    if not pid: return 0
    w = pinmame_windows(pid)
    return w[0] if w else 0

# the maker's script's window: 256x38. The cabinet's PinMAME runs full screen, its window without a caption or a frame,
# so there that is its picture's size too, which PinMAME draws at its own size at the top left: 191x38, what the game
# takes. VPMU's runs in a window, with a caption: its client is made 256x38 (past PinMAME's least window size, 200), and
# the picture calls see the client at the window's 0,0 (window_picture_standins)
_PINMAME_CLIENT = (256, 38)

def pinmame_client_at(hwnd):
    """where the client of a window is in it (the frame's left and top)"""
    import ctypes
    U, W = _window_api()
    r, o = W.RECT(), W.POINT(0, 0)
    U.GetWindowRect(hwnd, ctypes.byref(r))
    U.ClientToScreen(hwnd, ctypes.byref(o))
    return o.x - r.left, o.y - r.top

def _place_pinmame(proc, front):
    """what the maker's script does to its window (the title PINMAME; its picture 256x38), as long as it runs, where no
    one sees it: on a screen, at the top left of `front` (VPX's window, the front one when PinMAME started) and just
    behind it (VPMU_PROC_PINMAME_AT=x,y: there instead, the order kept), not activated, at once whenever PinMAME shows
    or moves it (it does, starting), by the window events of its process; and the front window given back to `front`
    should PinMAME take it (in VPX the library keeps it from that). A tool window: no taskbar button.
    On a screen, not off them: PinMAME draws with DirectDraw, which draws only where a screen is, behind other
    windows too. Off the screens (measured 12-23) its window held black or a frame of long before, and the game's
    reads with it; asking Windows for its picture at each read (PrintWindow) followed it only now and then, and
    stalled PinMAME (its board's watchdog ran out for seconds; once it hung). Behind a window on a screen the reads
    follow the 1991 game, with no stalls"""
    import ctypes
    U, W = _window_api()

    class MONITORINFO(ctypes.Structure):
        _fields_ = [('cbSize', W.DWORD), ('rcMonitor', W.RECT), ('rcWork', W.RECT), ('dwFlags', W.DWORD)]

    at = os.environ.get('VPMU_PROC_PINMAME_AT', '')
    try:
        x, y = [int(v) for v in at.split(',')]
        behind = None
    except ValueError:
        behind = front if front and U.IsWindow(front) else None
        # VPX's window's top left, on its screen (the screen's, should the window start off it); with no front
        # window the main screen's, at the bottom of the order
        mi = MONITORINFO()
        mi.cbSize = ctypes.sizeof(mi)
        U.GetMonitorInfoW(U.MonitorFromWindow(behind, 1), ctypes.byref(mi))          # MONITOR_DEFAULTTOPRIMARY
        fr = W.RECT()
        if not behind or not U.GetWindowRect(behind, ctypes.byref(fr)): fr = mi.rcMonitor
        m = mi.rcMonitor
        x, y = min(max(fr.left, m.left), m.right - 1), min(max(fr.top, m.top), m.bottom - 1)
        if not behind: behind = W.HWND(1)                                    # HWND_BOTTOM
    seen = set()
    title, cls = ctypes.create_unicode_buffer(64), ctypes.create_unicode_buffer(64)

    class PLACEMENT(ctypes.Structure):
        _fields_ = [('length', ctypes.c_uint), ('flags', ctypes.c_uint), ('showCmd', ctypes.c_uint), ('ptMin', W.POINT),
                    ('ptMax', W.POINT), ('rcNormal', W.RECT)]

    def ours(hwnd):
        owner = W.DWORD()
        U.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
        if owner.value != proc.pid or U.GetParent(hwnd) or U.GetWindow(hwnd, 4): return False   # 4: GW_OWNER
        U.GetClassNameW(hwnd, cls, 64)
        return cls.value == u'MAME'

    def place(hwnd):
        if not ours(hwnd) or not U.IsWindowVisible(hwnd): return
        U.GetWindowTextW(hwnd, title, 64)
        if title.value != u'PINMAME': U.SetWindowTextW(hwnd, u'PINMAME')
        ex = U.GetWindowLongW(hwnd, -20) & 0xffffffff
        if not ex & 0x80 or ex & 0x40000:
            # no taskbar button or Alt+Tab entry (one that shows nothing, and takes the front from VPX when clicked):
            # a tool window, not an app window; Windows takes a window off the taskbar only while it is hidden
            U.ShowWindow(hwnd, 0)                                          # SW_HIDE
            U.SetWindowLongW(hwnd, -20, (ex | 0x80) & ~0x40000 & 0xffffffff)   # WS_EX_TOOLWINDOW, not WS_EX_APPWINDOW
            U.ShowWindow(hwnd, 4)                                          # SW_SHOWNOACTIVATE
        r = W.RECT(0, 0, _PINMAME_CLIENT[0], _PINMAME_CLIENT[1])
        U.AdjustWindowRectEx(ctypes.byref(r), U.GetWindowLongW(hwnd, -16) & 0xffffffff, False, U.GetWindowLongW(hwnd, -20) & 0xffffffff)
        w, h = r.right - r.left, r.bottom - r.top
        if U.IsIconic(hwnd):
            pl = PLACEMENT()
            pl.length = ctypes.sizeof(pl)
            U.GetWindowPlacement(hwnd, ctypes.byref(pl))
            pl.flags, pl.showCmd = 0, 4                                    # SW_SHOWNOACTIVATE
            pl.rcNormal = W.RECT(x, y, x + w, y + h)
            U.SetWindowPlacement(hwnd, ctypes.byref(pl))
        now = W.RECT()
        U.GetWindowRect(hwnd, ctypes.byref(now))
        moved = (now.left, now.top, now.right - now.left, now.bottom - now.top) != (x, y, w, h)
        # behind VPX's window: next to it in the order (VPX's window first); else the last
        if behind is None: reorder = False
        elif behind == front: reorder = U.GetWindow(front, 2) != hwnd                # GW_HWNDNEXT
        else: reorder = U.GetWindow(hwnd, 1) != hwnd                                 # GW_HWNDLAST
        if moved or reorder:
            # SWP_NOACTIVATE, SWP_NOOWNERZORDER; SWP_NOSENDCHANGING: past PinMAME's least size; SWP_NOZORDER without behind
            U.SetWindowPos(hwnd, behind, x, y, w, h, 0x0010 | 0x0200 | 0x0400 | (0 if behind is not None else 0x0004))
        if hwnd not in seen:
            seen.add(hwnd)
            note("the maker's PinMAME: its window is PINMAME, at %d,%d, %s, its picture %dx%d, not activated"
                 % (x, y, 'where it was asked' if behind is None else 'behind VPX\'s window' if behind == front
                    else 'at the bottom', _PINMAME_CLIENT[0], _PINMAME_CLIENT[1]))

    K = ctypes.WinDLL('kernel32')
    U.AttachThreadInput.argtypes = [W.DWORD, W.DWORD, W.BOOL]

    def give_back(hwnd):
        """the front window back to `front`. Windows lets only the front window's process hand it on, so with
        PinMAME's in front (not ours) this thread shares its thread's input for that moment"""
        if U.SetForegroundWindow(front): return True
        theirs, mine = U.GetWindowThreadProcessId(hwnd, None), K.GetCurrentThreadId()
        joined = bool(theirs and theirs != mine and U.AttachThreadInput(mine, theirs, True))
        try:
            return bool(U.SetForegroundWindow(front))
        finally:
            if joined: U.AttachThreadInput(mine, theirs, False)

    took, failed, again = [0], [0], [0]
    def on_event(hook, event, hwnd, obj, child, thread, when):
        try:
            if event == 3:                                                 # EVENT_SYSTEM_FOREGROUND
                if hwnd and front and ours(hwnd):
                    back = give_back(hwnd)
                    if took[0] < 3: note("the maker's PinMAME took the front window: given back to VPX's (%s)" % bool(back))
                    took[0] += 1
            elif obj == 0 and child == 0 and hwnd:                         # OBJID_WINDOW, CHILDID_SELF
                place(hwnd)
        except Exception as e:
            if failed[0] < 3: note("the maker's PinMAME's window: a window event (%s) failed: %s" % (event, e))
            failed[0] += 1
    proc_type = ctypes.WINFUNCTYPE(None, W.HANDLE, W.DWORD, W.HWND, ctypes.c_long, ctypes.c_long, W.DWORD, W.DWORD)
    callback = proc_type(on_event)
    # EVENT_OBJECT_SHOW .. EVENT_OBJECT_LOCATIONCHANGE of its process; EVENT_SYSTEM_FOREGROUND of any; out of context
    hooks = [U.SetWinEventHook(0x8002, 0x800B, None, callback, proc.pid, 0, 0), U.SetWinEventHook(3, 3, None, callback, 0, 0, 0)]
    msg = ctypes.create_string_buffer(64)
    try:
        while proc.poll() is None:
            for hwnd in pinmame_windows(proc.pid): place(hwnd)
            # PinMAME's window still in front (Windows refuses the hand back now and then, as while one types in
            # another window): again each half second, for a minute; another program's window in front is left be
            fg = U.GetForegroundWindow()
            if front and fg and fg != front and ours(fg) and again[0] < 120:
                again[0] += 1
                if give_back(fg):
                    note("the maker's PinMAME's front window given back to VPX's, at the %d. try again" % again[0])
                    again[0] = 0
                elif again[0] == 120: note("the maker's PinMAME keeps the front window: not given back in a minute")
            U.MsgWaitForMultipleObjects(0, None, False, 500, 0x04ff)       # QS_ALLINPUT: the hooks' events come as messages
            while U.PeekMessageW(msg, None, 0, 0, 1):                       # PM_REMOVE
                U.TranslateMessage(msg)
                U.DispatchMessageW(msg)
    finally:
        for h in hooks:
            if h: U.UnhookWinEvent(h)

def _copy_from_set(a, o):
    """a file of the set (a) to the state folder's copy of its folder (o), when the game has none there"""
    i = SET.entry(a) if SET is not None else None
    if i is None or _lexists(o): return False
    _makedirs_for(o)
    f = _open(o, 'wb')
    try:
        f.write(SET.read(i))
    finally:
        f.close()
    return True

# --- the original game off Windows, where the maker's PinMAME does not run (src/proc/proc_original.h): VPX's PinMAME
#     plugin plays the ROM instead. The game's os.system waits here as it waits for the maker's program: VPMU is asked on
#     the board's link, "<token> original <rom> <its zip in the set, or -> <ms>", and says "end <code>" when it is over.
#     What to play is on the game's own command line (-rp <ROMs' folder> <rom>); how long Start is held to end it is in
#     the maker's settings file named there (-p-roc <file>: exitButtonHoldTime)
_PINMAME_VALUES = ('-rp', '-rompath', '-p-roc', '-sound_mode', '-audio_latency', '-dmd_red', '-dmd_green', '-dmd_blue',
                   '-volume', '-inipath', '-cfg_directory', '-nvram_directory')     # its options that take a value

#     Meanwhile the game's AlphaNumeric mode shows the 1991 game's display on the machine's own. On the cabinet it takes
#     a picture of PinMAME's window each frame, 191x38 bytes (a lit pixel -1), and looks at one point for each segment:
#     2 rows of 16 characters, a cell of 12x26 each. Pixel (190, 9), on the window's frame, is 49 when it is that
#     window. Here VPMU sends the segments ("seg", 4 hex digits a character) and the picture is made of them
_PICTURE_W, _PICTURE_H, _PICTURE_FRAME = 191, 38, (190, 9, 49)
_CELL_W, _CELL_H, _CELLS_A_ROW = 12, 26, 16
_SEGMENT_AT = {0: (1, 0), 5: (0, 1), 8: (1, 1), 9: (4, 1), 10: (7, 1), 1: (8, 1), 6: (1, 5), 11: (5, 5), 4: (0, 6),
               14: (3, 6), 13: (4, 6), 12: (5, 6), 2: (8, 6), 3: (1, 10), 7: (10, 10), 15: (9, 11)}
_NO_PICTURE = (0,) * (_PICTURE_W * _PICTURE_H)     # no PinMAME's window: the game leaves it undrawn
_ORIGINAL = {'segments': None, 'drawn': None, 'picture': _NO_PICTURE}     # segments: None while no original game plays

def original_picture(segments):
    px = [0] * (_PICTURE_W * _PICTURE_H)
    x, y, value = _PICTURE_FRAME
    px[y * _PICTURE_W + x] = value
    for n, lit in enumerate(segments[:2 * _CELLS_A_ROW]):
        row, col = divmod(n, _CELLS_A_ROW)
        for bit, (x, y) in _SEGMENT_AT.items():
            if (lit >> bit) & 1: px[(y + _CELL_H * row) * _PICTURE_W + x + _CELL_W * col] = -1
    return tuple(px)

def original_display():
    """game.modes.alphanumeric is imported: its picture is made of what VPMU sends, not taken from a window"""
    cls = getattr(sys.modules.get('game.modes.alphanumeric'), 'AlphaNumeric', None)
    if not hasattr(cls, 'enter_frame'): return
    def enter_frame(self, *a, **k):
        segments = _ORIGINAL['segments']
        if segments is not None and segments != _ORIGINAL['drawn']:
            _ORIGINAL['drawn'], _ORIGINAL['picture'] = segments, original_picture(segments)
        self.alphanumeric_pixels = _NO_PICTURE if segments is None else _ORIGINAL['picture']
    cls.enter_frame = enter_frame
    note("the original game's display comes from VPX's PinMAME plugin")

def hold_time(path):
    """the ms Start is held to end the original game, by the maker's settings file; 0: not said"""
    import re
    try:
        entry = SET.entry(path) if SET is not None else None
        if entry is not None: data = SET.read(entry)
        else:
            f = _open(path, 'rb')
            try: data = f.read()
            finally: f.close()
    except (IOError, OSError) as e:
        note("the settings of the game's PinMAME (%s): %s" % (path, e))
        return 0
    m = re.search(br'exitButtonHoldTime\s*:\s*([0-9]+)', data)
    return int(m.group(1)) if m else 0

def original_game(args):
    import re, socket
    rom, roms, settings, i = None, 'roms', None, 0
    while i < len(args):
        word, value = args[i], args[i + 1] if i + 1 < len(args) else None
        i += 1
        if word[:1] == '>' or word[1:2] == '>': continue     # cmd.exe's redirections (>nul 2>&1)
        if word.lower() in _PINMAME_VALUES and value is not None:
            if word.lower() in ('-rp', '-rompath'): roms = value
            if word.lower() == '-p-roc': settings = value
            i += 1
        elif word[:1] != '-' and rom is None: rom = word
    link = re.match(r'tcp:([0-9.]+):([0-9]+)#([0-9a-f]+)$', os.environ.get('VPMU_PROC_LINK', ''))
    if not rom or not link:
        note("the original game: %s; not played" % ('no board link to ask VPMU on' if rom else 'no ROM on the command line'))
        return 1
    # by the game's working folder: it goes into pinmame/ first
    here = where(CWD[0] if SET is not None else _getcwd())[0]
    in_code = code_part(os.path.normpath(os.path.join(here, roms.replace('\\', '/'), rom + '.zip')))
    in_set = '/'.join(['game'] + CODE_PARTS + in_code.split(os.sep)) if in_code else '-'
    hold = hold_time(for_read(os.path.normpath(os.path.join(here, settings.replace('\\', '/'))))) if settings else 0
    note("the original game: VPMU is asked to play %s (%s), Start held for %d ms ends it" % (rom, in_set, hold))
    started, answer, rest = monotonic(), None, b''
    s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    try:
        s.connect((link.group(1), int(link.group(2))))
        s.sendall(('%s original %s %s %d\n' % (link.group(3), rom, in_set, hold)).encode('ascii'))
        _ORIGINAL['segments'] = [0] * (2 * _CELLS_A_ROW)
        while answer is None:
            got = s.recv(4096)
            if not got: break
            lines = (rest + got).split(b'\n')
            rest = lines.pop()
            for words in [line.split() for line in lines]:
                if words[:1] == [b'end']: answer = int(words[1])
                elif words[:1] == [b'seg']: _ORIGINAL['segments'] = [int(x, 16) for x in words[1:]]
    except (socket.error, ValueError) as e:
        note('the original game: the board link: %s' % e)
    finally:
        _ORIGINAL['segments'] = None
        s.close()
    code = 1 if answer is None else answer
    note('the original game ended (%d) after %.0f s: the menu is back' % (code, monotonic() - started))
    return code

def _ftd2xx_as_ours(folder):
    """the FTD2XX.dll beside the game's PinMAME, which Add a game put there, as this VPMU has it (ftd2xx32.dll beside this
    file): the one of the VPMU it was added with stays there when VPMU is installed again. Its line of Add a game's
    record too, which tells the app that the file is as it was made"""
    import hashlib
    ours, there = os.path.join(os.path.dirname(_abspath(__file__)), 'ftd2xx32.dll'), os.path.join(folder, 'FTD2XX.dll')
    if not _isfile(ours) or not _isfile(there): return
    def data(path):
        with _open(path, 'rb') as f: return f.read()
    def put(path, what):
        with _open(path + '.vpmu-new', 'wb') as f: f.write(what)
        if _lexists(path): _remove(path)
        _rename(path + '.vpmu-new', path)
    try:
        dll = data(ours)
        if data(there) == dll: return
        put(there, dll)
        record = os.path.join(folder, 'vpmu-pinmame.txt')
        if _isfile(record):
            line = ('file %s %d FTD2XX.dll' % (hashlib.sha256(dll).hexdigest(), len(dll))).encode('ascii')
            put(record, b'\n'.join(line if l.startswith(b'file ') and l.rstrip().endswith(b' FTD2XX.dll') else l
                                   for l in data(record).split(b'\n')))
        note("the FTD2XX.dll beside the game's PinMAME is of another VPMU: this one's put there")
    except EnvironmentError as e:
        note("the FTD2XX.dll beside the game's PinMAME is of another VPMU, and this one's cannot be put there: %s" % e)

def maker_pinmame(cmd):
    """the game's os.system: its PinMAME, or the maker's window script; None: neither (refused)"""
    import shlex, threading
    words = [w.strip('"') for w in shlex.split(cmd, posix=False)]
    if len(words) == 2 and words[0].upper() == 'START' and words[1].lower().endswith('.ahk'):
        note("the game's os.system %r: the maker's script that names and places PinMAME's window; VPMU places it (not run)" % cmd)
        return 0
    if not words or os.path.basename(words[0].replace('\\', '/')).lower() != 'pinmamep.exe': return None
    if not WINDOWS: return original_game(words[1:])
    # cmd.exe's redirections (>nul 2>&1): PinMAME's output goes to a log of its own
    args = [w for w in words[1:] if not (w[:1] == '>' or w[1:2] == '>')]
    program, _ = where(words[0])
    entry = SET.entry(program) if SET is not None else None
    if entry is None:
        note("the game's PinMAME: %s is not in the set; not run" % words[0])
        return 1
    folder = os.path.join(os.path.dirname(_abspath(__file__)), 'pinmame', '%08x' % (entry.CRC & 0xffffffff))
    exe = os.path.join(folder, 'pinmamep.exe')
    _ftd2xx_as_ours(folder)
    if not _isfile(exe) or not _isfile(os.path.join(folder, 'FTD2XX.dll')):
        note("the game's PinMAME (%s, CRC %08x) is not installed beside VPMU (%s, with FTD2XX.dll): Add a game installs it "
             "with the set; not run" % (words[0], entry.CRC & 0xffffffff, folder))
        return 1
    here, cwd = where(CWD[0])
    cwd = cwd or here
    copied = 0
    if SET is not None and SET.isdir(here):
        for name in SET.names(here):
            a = os.path.join(here, name)
            if SET.entry(a) is not None and not name.lower().endswith(('.exe', '.ahk')):
                copied += _copy_from_set(a, os.path.join(cwd, name))
            elif SET.isdir(a):
                for sub in SET.names(a):
                    copied += _copy_from_set(os.path.join(a, sub), os.path.join(cwd, name, sub))
    for w in args:
        if w[:1] != '-' and ('\\' in w or '/' in w or '.' in w):
            a, o = where(w)
            if o is not None: copied += _copy_from_set(a, o)
    if not _isdir(cwd): _makedirs(cwd)
    ini = os.path.join(cwd, 'mame.ini')
    if not _lexists(ini):
        f = _open(ini, 'w')
        f.write(_PINMAME_INI)
        f.close()
        note("made the cabinet's mame.ini for its PinMAME: in a window, not maximized")
    # silent, but its sound board still runs: without one (-nosound) the 1991 game waits for it at its start
    if os.environ.get('VPMU_PROC_MUTE') == '1': args += ['-volume', '-32']
    log_path = os.path.join(STATE, 'vpmu', 'pinmame.log')
    _makedirs_for(log_path)
    log = _open(log_path, 'a')
    note("the game runs its PinMAME (the original game): %s %s, in %s (%d of the set's files put there)"
         % (exe, ' '.join(args), cwd, copied))
    started = monotonic()
    front = _window_api()[0].GetForegroundWindow()
    shown = subprocess.STARTUPINFO()
    shown.dwFlags |= 1          # STARTF_USESHOWWINDOW: its window's first show,
    shown.wShowWindow = 4       # SW_SHOWNOACTIVATE: shown but not activated
    try:
        proc = _Popen([exe] + args, cwd=cwd, stdin=_open(os.devnull, 'rb'), stdout=log, stderr=subprocess.STDOUT,
                      startupinfo=shown, creationflags=0x08000000)    # CREATE_NO_WINDOW: its console's
    except OSError as e:
        log.close()
        note("the game's PinMAME did not start: %s" % e)
        return 1
    _PINMAME['pid'] = proc.pid
    t = threading.Thread(target=_place_pinmame, args=(proc, front), name='VPMU PinMAME window')
    t.daemon = True
    t.start()
    code = proc.wait()
    _PINMAME['pid'] = None
    log.close()
    note("the game's PinMAME ended (exit code %s) after %.0f s" % (code, monotonic() - started))
    return code

# --- a game that runs parts of itself in processes of their own (Bride of Pinbot 2.0's dot display and its online
#     scores: multiprocessing.Process, each talking to the game through a multiprocessing.Pipe). Each runs as a thread of
#     the game's own process, as the cabinet's would run beside it: the display draws its window in the same host, which
#     takes its frames. A pipe's end hands over a copy of what is sent, as a real pipe does (pickled). Such a part looks
#     for work by polling its end in a loop of its own, at once again when there is none: a process of its own spins a
#     core, a thread would hold the game's interpreter, so its end waits a little for something to come instead
#     (VPMU_PROC_STANDINS multiprocessing)
_WORKER_WAIT = 0.01

def multiprocessing_standins():
    import threading, multiprocessing, pickle
    from collections import deque

    class Box(object):
        """what one end sends and the other receives, in order. As a pipe between processes does, it holds only so much:
        the sender waits for the receiver then (Bride of Pinbot 2.0's display is sent a frame a tick; where it draws
        slower than that, it would fall further and further behind). After a second it no longer does"""
        LIMIT, WAIT = 4, 1.0
        def __init__(self):
            self.items, self.changed = deque(), threading.Condition()
        def put(self, data):
            with self.changed:
                if len(self.items) >= Box.LIMIT:
                    until = monotonic() + Box.WAIT
                    while len(self.items) >= Box.LIMIT:
                        left = until - monotonic()
                        if left <= 0: break
                        self.changed.wait(min(left, 0.05))
                self.items.append(data)
                self.changed.notify_all()
        def ready(self, wait):
            if self.items or not wait: return bool(self.items)
            with self.changed:
                if not self.items: self.changed.wait(wait)
                return bool(self.items)
        def take(self):
            with self.changed:
                while not self.items: self.changed.wait()
                data = self.items.popleft()
                self.changed.notify_all()
                return data

    class Connection(object):
        """an end of multiprocessing.Pipe"""
        def __init__(self, inbox, outbox):
            self._in, self._out, self.closed, self.worker = inbox, outbox, False, False
        def send(self, obj): self._out.put(pickle.dumps(obj, pickle.HIGHEST_PROTOCOL))
        def recv(self): return pickle.loads(self._in.take())
        def send_bytes(self, buf, offset=0, size=None):
            self._out.put(('b', bytes(buf[offset:None if size is None else offset + size])))
        def recv_bytes(self, maxlength=None):
            data = self._in.take()
            return data[1] if isinstance(data, tuple) else data
        def poll(self, timeout=0.0):
            wait = _WORKER_WAIT if self.worker and not timeout else (timeout or 0.0)
            return self._in.ready(None if timeout is None else wait)
        def close(self): self.closed = True
        def fileno(self): raise IOError(errno.EBADF, 'a pipe between threads here')

    def Pipe(duplex=True):
        a, b = Box(), Box()
        return Connection(a, b), Connection(b, a)   # one-way (duplex False): the first receives, the second sends

    class Process(threading.Thread):
        """multiprocessing.Process: a thread of the game's own process"""
        _count = [0]
        def __init__(self, group=None, target=None, name=None, args=(), kwargs=None):
            Process._count[0] += 1
            threading.Thread.__init__(self, None, None, name or 'Process-%d' % Process._count[0])
            self._target_, self._args_, self._kwargs_ = target, tuple(args), dict(kwargs or {})
            self.exitcode, self.pid, self.authkey = None, os.getpid(), b''
            for a in self._args_:
                if isinstance(a, Connection): a.worker = True
        def run(self):
            note('a part of the game that is a process of its own on the cabinet runs as a thread here: %s (%s)'
                 % (self.name, getattr(self._target_, '__module__', '?') + '.' + getattr(self._target_, '__name__', '?')))
            try:
                if self._target_: self._target_(*self._args_, **self._kwargs_)
                self.exitcode = 0
            except SystemExit as e:
                self.exitcode = e.code if isinstance(e.code, int) else 1
            except BaseException:
                self.exitcode = 1
                note('%s stopped with an error:\n%s' % (self.name, traceback.format_exc()))
        def terminate(self):
            note('%s: terminate, which a thread cannot be (it ends with the game)' % self.name)

    multiprocessing.Process, multiprocessing.Pipe = Process, Pipe
    note('multiprocessing stands in: Process (a thread), Pipe')


# --- files the cabinet has below /game that the game reads and its update does not bring (VPMU_PROC_FILES)
def made_files(spec):
    for name in [x for x in spec.split(',') if x]:
        target = os.path.join(STATE, *name.split('/'))
        if _lexists(target): continue
        _makedirs_for(target)
        _open(target, 'wb').close()
        note("made the cabinet's %s (empty, as a new cabinet has it)" % name)


# --- the lifeline (Linux, VPMU_PROC_LIFELINE=<fd>): a game with no display, whose host would end it, ends with the
#     program that started it. A thread waits on the pipe's end; when it closes (the program stops the game, or goes),
#     the game's process group is ended. Taken before the game's os.kill is refused below
_lifeline_kill, _lifeline_exit = getattr(os, 'kill', None), os._exit
def lifeline(fd):
    import threading, signal
    fd = int(fd)
    def watch():
        try:
            while os.read(fd, 64): pass
        except OSError:
            pass
        note('the lifeline closed: the game ends')
        try:
            _lifeline_kill(0, signal.SIGKILL)
        finally:
            _lifeline_exit(1)
    t = threading.Thread(target=watch, name='vpmu-lifeline')
    t.daemon = True
    t.start()

# --- no shell
def refused(what, args):
    note('refused %s %r' % (what, args[0] if args else ''))

def no_system(*a, **k):
    if 'pinmame' in STANDINS and a and isinstance(a[0], _text):
        r = maker_pinmame(a[0])
        if r is not None: return r
    refused('os.system', a); return 1
def no_popen(*a, **k):
    refused('os.popen', a); return io.BytesIO(b'')
def no_process(what):
    def f(*a, **k):
        refused(what, a); raise OSError(errno.EPERM, 'the cabinet runs no programs here')
    return _func(f)
class no_popen_class(object):
    """subprocess.Popen: nothing runs; the program is taken to have ended at once, exit code 1 and no output, as
    subprocess.call and os.system have it here. Python's own library starts programs to look about (ctypes'
    find_library runs ldconfig and gcc on Linux) and takes their failing in its stride, not a Popen that raises"""
    def __init__(self, args, *a, **k):
        refused('subprocess.Popen', (args,))
        self.args, self.pid, self.returncode = args, 0, 1
        pipe = subprocess.PIPE
        self.stdin = io.BytesIO() if k.get('stdin') == pipe else None
        self.stdout = io.BytesIO(b'') if k.get('stdout') == pipe else None
        self.stderr = io.BytesIO(b'') if k.get('stderr') == pipe else None
    def communicate(self, input=None, timeout=None):
        return (b'' if self.stdout is not None else None, b'' if self.stderr is not None else None)
    def poll(self): return self.returncode
    def wait(self, timeout=None): return self.returncode
    def send_signal(self, sig): pass
    def terminate(self): pass
    def kill(self): pass
    def __enter__(self): return self
    def __exit__(self, *a): return False

def master_volume(a):
    """the game's master volume (its volume buttons, its settings): `amixer sset Master N%` is the cabinet's sound card.
    Here it goes to what plays the game's sound: VPMU's display, told by a datagram (VPMU_PROC_DISPLAY), or the game's
    own mixer (own_mixer). True when it did"""
    port = os.environ.get('VPMU_PROC_DISPLAY', '').split('=')[-1]
    c = a[0] if a else None
    if not port.isdigit() and not _mixer: return False
    if not isinstance(c, (list, tuple)) or len(c) < 4 or c[0] != 'amixer' or 'Master' not in c: return False
    for x in c[1:]:
        try:
            if str(x).endswith('%'): v = float(str(x)[:-1]) / 100.0
            else: continue
        except ValueError: continue
        v = min(1.0, max(0.0, v))
        try:
            if port.isdigit():
                import socket
                u = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
                u.sendto(('{"vpmu": {"masterVolume": %.4f}}' % v).encode('ascii'), ('127.0.0.1', int(port)))
                u.close()
            else:
                _mixer[0].vpmu_mix_volume(v)
            note("master volume %g%% to the %s" % (v * 100, 'display' if port.isdigit() else "game's mixer"))
            return True
        except Exception as e:
            note('master volume: %s' % e)
            return False
    return False

def no_call(*a, **k):
    if master_volume(a): return 0
    refused('subprocess.call', a); return 1
def no_check(what):
    def f(*a, **k):
        refused(what, a); raise subprocess.CalledProcessError(1, a[0] if a else k.get('args'))
    return _func(f)

os.system = _func(no_system)
for name in ('popen', 'popen2', 'popen3', 'popen4'):
    if hasattr(os, name): setattr(os, name, _func(no_popen))
for name in [n for n in dir(os) if n.startswith('spawn') or n.startswith('exec')] + ['startfile', 'kill', 'killpg']:
    if hasattr(os, name): setattr(os, name, no_process('os.' + name))
_Popen = subprocess.Popen     # the maker's PinMAME's (VPMU_PROC_STANDINS pinmame): no other program runs
subprocess.Popen = no_popen_class
subprocess.call = _func(no_call)
subprocess.check_call = no_check('subprocess.check_call')
subprocess.check_output = no_check('subprocess.check_output')
if hasattr(subprocess, 'run'): subprocess.run = no_process('subprocess.run')

_forced = {}     # the files the game had put on the disk, and when it last asked

def forced(f):
    """fsync, fdatasync: a file the game saves over and over (Galactic Tank Force and Barry O's BBQ Challenge: the
    players' data, once a second, in the thread that runs the game) is on the disk soon after without the game waiting
    for it, which on a busy one is a third of a second in every second. The first time, and one not asked for in the
    last 5 s (settings, high scores), it waits, as on the cabinet"""
    def g(file, *a, **k):
        name = getattr(file, 'name', None)
        if isinstance(name, _text):
            now, last = monotonic(), _forced.get(name)
            _forced[name] = now
            if last is not None and 0 <= now - last < 5: return None
        return f(file, *a, **k)
    return _func(g)

os.fsync = forced(os.fsync)
os.fdatasync = forced(os.fdatasync) if hasattr(os, 'fdatasync') else os.fsync


# --- the cabinet's memory and load, which a game logs (Rick and Morty, at each reset), where the OS has neither
def meminfo():
    """/proc/meminfo, as Linux writes it, from Windows' own numbers"""
    import ctypes
    class Status(ctypes.Structure):
        _fields_ = [('size', ctypes.c_uint32), ('load', ctypes.c_uint32)] + \
                   [(n, ctypes.c_uint64) for n in ('total', 'free', 'page', 'pagefree', 'virtual', 'virtualfree', 'more')]
    s = Status(size=ctypes.sizeof(Status))
    ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(s))
    return ''.join('%-16s%8d kB\n' % (n + ':', v // 1024) for n, v in
                   (('MemTotal', s.total), ('MemFree', s.free), ('MemAvailable', s.free))).encode('ascii')

if not hasattr(os, 'getloadavg'): os.getloadavg = _func(lambda: (0.0, 0.0, 0.0))


# --- the clock as the cabinet's C library has it. Windows' own refuses, with an error that stops the game, the formats of
#     glibc it does not know (Hot Wheels' race time is '%-M:%S': minutes without a leading 0) and times before 1970
import re
if WINDOWS:
    import datetime
    _strftime, _gmtime, _localtime = time.strftime, time.gmtime, time.localtime
    _FORMAT = re.compile(r'%([-_0^#]*)(\d*)([EO]?)(.)', re.S)
    _SHORT = { 'D': '%m/%d/%y', 'F': '%Y-%m-%d', 'R': '%H:%M', 'T': '%H:%M:%S', 'r': '%I:%M:%S %p', 'h': '%b' }
    _SIGNS = { 'n': '\n', 't': '\t', '%': '%' }

    def _numbers(d, t):
        """a directive's number, its width and what fills it; None: not a number"""
        if d in 'GgV':
            year, week, _ = datetime.date(t[0], t[1], t[2]).isocalendar()
            return { 'G': (year, 4, '0'), 'g': (year % 100, 2, '0'), 'V': (week, 2, '0') }[d]
        if d == 's': return int(time.mktime(tuple(t))), 1, '0'
        if d in 'UW': return int(_strftime('%' + d, t)), 2, '0'
        hour = t[3] % 12 or 12
        return { 'C': (t[0] // 100, 2, '0'), 'd': (t[2], 2, '0'), 'e': (t[2], 2, ' '), 'H': (t[3], 2, '0'),
                 'k': (t[3], 2, ' '), 'I': (hour, 2, '0'), 'l': (hour, 2, ' '), 'j': (t[7], 3, '0'), 'm': (t[1], 2, '0'),
                 'M': (t[4], 2, '0'), 'S': (t[5], 2, '0'), 'u': (t[6] + 1, 1, '0'), 'w': ((t[6] + 1) % 7, 1, '0'),
                 'y': (t[0] % 100, 2, '0'), 'Y': (t[0], 4, '0') }.get(d)

    def strftime(fmt, t=None):
        if t is None: t = _localtime()
        def one(m):
            flags, width, _, d = m.groups()
            fill = [x for x in flags if x in '-_0'][-1:]
            n = _numbers(d, t)
            if n is not None:
                text, wide, pad = str(n[0]), n[1], n[2]
                if fill: pad = '0' if fill == ['0'] else ' '
                if width: wide = int(width)
                elif fill == ['-']: wide = 0
                return text.rjust(wide, pad)
            if d in _SHORT: text = strftime(_SHORT[d], t)
            elif d in _SIGNS: text = _SIGNS[d]
            elif d == 'P': text, flags = _strftime('%p', t).lower(), ''
            elif d == 'z':
                off = -(time.altzone if t[8] > 0 else time.timezone) // 60
                text = '%s%02d%02d' % ('-' if off < 0 else '+', abs(off) // 60, abs(off) % 60)
            elif d in 'aAbBcpxXZ': text = _strftime('%' + d, t)
            else: return m.group(0)     # glibc leaves what it does not know as it stands
            if '^' in flags: text = text.upper()
            if '#' in flags: text = text.lower() if d in 'pZ' else text.upper()
            return text.rjust(int(width), '0' if fill == ['0'] else ' ') if width else text
        return _FORMAT.sub(one, fmt)

    def gmtime(s=None):
        if s is None or int(s) >= 0: return _gmtime(s)
        day = datetime.datetime(1970, 1, 1) + datetime.timedelta(seconds=int(s))
        return time.struct_time(day.timetuple()[:8] + (0,))

    def localtime(s=None):
        if s is None or int(s) >= 0: return _localtime(s)
        return gmtime(int(s) - time.timezone)

    # _func: logging keeps one in a class (its converter)
    time.strftime, time.gmtime, time.localtime = _func(strftime), _func(gmtime), _func(localtime)


# --- the locale: the cabinet's names (en_US.UTF-8), which Windows' C library may not take, as it names them
_setlocale = locale.setlocale
_WINDOWS_LOCALES = { 'en_us': 'English_United States.1252', 'en_gb': 'English_United Kingdom.1252',
                     'en_ca': 'English_Canada.1252', 'en_au': 'English_Australia.1252', 'de_de': 'German_Germany.1252',
                     'fr_fr': 'French_France.1252', 'es_es': 'Spanish_Spain.1252', 'it_it': 'Italian_Italy.1252',
                     'nl_nl': 'Dutch_Netherlands.1252' }
def setlocale(category, loc=None):
    try:
        return _setlocale(category, loc)
    except locale.Error:
        if not WINDOWS or loc is None or loc in ('', 'C'): raise
        name = loc if isinstance(loc, _text) else (loc[0] or '')
        lang = name.split('.')[0].split('@')[0].lower().replace('-', '_')
        for alt in [x for x in (_WINDOWS_LOCALES.get(lang), lang.replace('_', '-')) if x]:
            try:
                r = _setlocale(category, alt)
                note('locale %r is %r here' % (loc, r))
                return r
            except locale.Error:
                pass
        raise
locale.setlocale = setlocale
if not hasattr(locale, 'format'): locale.format = locale.format_string


# --- the cabinet's own settings file (VPMU_PROC_CONFIG), made once as a new cabinet has it
def cabinet_config(spec):
    parts = spec.split(';')
    dest, _, src = parts[0].partition('=')
    target = os.path.join(STATE, *dest.split('/'))
    if _lexists(target): return
    edits = [x for x in parts[1:] if x.partition('=')[0]]
    import yaml
    cfg = {}
    if src:     # else the settings are only the keys given (Hot Wheels' update has no config.yaml)
        f = builtins.open(os.path.join(CODE, *src.split("/")))    # a file of the set (its zip, too)
        try:
            cfg = yaml.safe_load(f) or {}
        finally:
            f.close()
    for edit in edits:
        key, _, value = edit.partition('=')
        path, d = key.split('.'), cfg
        for k in path[:-1]:
            if not isinstance(d.get(k), dict): d[k] = {}
            d = d[k]
        if value == '': d.pop(path[-1], None)
        else: d[path[-1]] = yaml.safe_load(value)
    if not _isdir(os.path.dirname(target)): _makedirs(os.path.dirname(target))
    out = _open(target, 'w')
    try:
        out.write("# The cabinet's own settings, made by VPMU at the first boot from %s with: %s\n"
                  % ("the update's " + src if src else 'nothing', '; '.join(edits)))
        yaml.safe_dump(cfg, out, default_flow_style=False)
    finally:
        out.close()
    note('made %s from %s (%s)' % (target, src or 'nothing', '; '.join(edits)))


# --- the game's own windows (VPMU_PROC_FRAMES): kept hidden, each frame taken as the game shows it, into the
#     library's block for that window (spooky_frames.h: a header, then two slots of 32-bit pixels, 0x00RRGGBB)
_HEADER = 128            # spooky_frames::data_offset()
_MAGIC = 0x52465053      # "SPFR"

_FRAMES = []             # [the blocks] once VPMU_PROC_FRAMES is set up: pygame_windows() takes them when pygame comes

def _mapped(b):
    """the block's mapping, made the first time; None when it is not there"""
    import ctypes, mmap
    if b['map'] is None:
        b['map'] = False
        try:
            if WINDOWS:
                tag = 'Local\\' + b['name']
                m = mmap.mmap(-1, _HEADER, tagname=tag)
                magic, slot = struct.unpack_from('<I', m, 0)[0], struct.unpack_from('<I', m, 8)[0]
                m.close()
                if magic == _MAGIC: m = mmap.mmap(-1, _HEADER + 2 * slot, tagname=tag)
            else:
                fd = _os_open('/dev/shm/' + b['name'], os.O_RDWR)
                try:
                    m = mmap.mmap(fd, 0)
                finally:
                    os.close(fd)
                magic, slot = struct.unpack_from('<I', m, 0)[0], struct.unpack_from('<I', m, 8)[0]
            if magic != _MAGIC or slot < b['w'] * b['h'] * 4:
                raise ValueError('not a block for a %dx%d window' % (b['w'], b['h']))
            b['map'], b['slot'] = m, slot
            b['buf'] = (ctypes.c_char * (_HEADER + 2 * slot)).from_buffer(m)
        except Exception as e:
            note('the %dx%d window is not taken: its block %s (%s)' % (b['w'], b['h'], b['name'], e))
    return b['map'] or None

def _put(b, w, h, fill):
    """a frame of w x h into the block's slot that is not the newest: fill(address) writes its pixels there (rows of
    w * 4 bytes) and says whether it did; then it is the newest"""
    import ctypes
    m = _mapped(b)
    if m is None: return False
    pitch = w * 4
    i = 1 - (struct.unpack_from('<I', m, 16)[0] & 1)    # the slot that is not the newest
    at = 32 + 32 * i
    seq = struct.unpack_from('<I', m, at)[0] | 1          # odd while it is written
    struct.pack_into('<I', m, at, seq)
    ok = fill(ctypes.addressof(b['buf']) + _HEADER + i * b['slot'])
    struct.pack_into('<IIII', m, at + 4, w, h, pitch, 0)
    struct.pack_into('<I', m, at, (seq + 1) & 0xffffffff)
    if not ok: return False
    struct.pack_into('<I', m, 16, i)
    struct.pack_into('<I', m, 20, (struct.unpack_from('<I', m, 20)[0] + 1) & 0xffffffff)
    b['frames'] += 1
    return True

def screens(spec):
    import ctypes
    wanted = []
    for item in spec.split():
        name, _, size = item.partition('=')
        try:
            w, h = [int(x) for x in size.split('x')]
        except ValueError:
            continue
        wanted.append({ 'name': name, 'w': w, 'h': h, 'map': None, 'renderer': None, 'frames': 0 })
    if not wanted: return
    _FRAMES[:] = [wanted]
    try:
        import sdl2, sdl2.ext
    except Exception as e:
        return note('no PySDL2 (%s): only a pygame window is taken' % e)
    errors = [0]

    def take(r):
        ren = r.sdlrenderer
        if not ren: return
        key = ctypes.cast(ren, ctypes.c_void_p).value
        b = None
        for x in wanted:
            if x['renderer'] == key: b = x
        if b is None:
            w, h = ctypes.c_int(), ctypes.c_int()
            if sdl2.SDL_GetRendererOutputSize(ren, ctypes.byref(w), ctypes.byref(h)) != 0: return
            for x in wanted:
                if x['renderer'] is None and (x['w'], x['h']) == (w.value, h.value):
                    x['renderer'], b = key, x
                    note('the game\'s %dx%d window goes to block %s' % (w.value, h.value, x['name']))
                    break
            if b is None: return
        def fill(address):
            target = sdl2.SDL_GetRenderTarget(ren)
            if target: sdl2.SDL_SetRenderTarget(ren, None)
            ok = sdl2.SDL_RenderReadPixels(ren, None, sdl2.SDL_PIXELFORMAT_RGB888, ctypes.c_void_p(address), b['w'] * 4)
            if target: sdl2.SDL_SetRenderTarget(ren, target)
            if ok != 0:
                if errors[0] < 5: note('a frame of the %dx%d window not read: %s' % (b['w'], b['h'], sdl2.SDL_GetError()))
                errors[0] += 1
            return ok == 0
        _put(b, b['w'], b['h'], fill)

    Window, Renderer = sdl2.ext.Window, sdl2.ext.Renderer
    _init, _present = Window.__init__, Renderer.present
    def init(self, title, size, position=None, flags=None):
        f = self.DEFAULTFLAGS if flags is None else flags
        f = (f | sdl2.SDL_WINDOW_HIDDEN) & ~(sdl2.SDL_WINDOW_SHOWN | sdl2.SDL_WINDOW_FULLSCREEN_DESKTOP)
        _init(self, title, size, position, f)
    def show(self):
        pass    # it stays hidden: PinMAME's screen shows it
    def present(self):
        try:
            take(self)
        except Exception:
            if errors[0] < 5: note('a frame not taken:\n' + traceback.format_exc())
            errors[0] += 1
        _present(self)
    Window.__init__, Window.show, Renderer.present = init, show, present
    note('the game\'s windows stay hidden; their frames go to %s' % spec)


# --- the game's videos (VPMU_PROC_PLAYER=ffpyplayer): procgame's nxpvideocontroller has a process of its own that
#     plays them with ffpyplayer and hands each frame back through a queue. Here a thread runs that process's function,
#     its queues are the thread's, and MediaPlayer, as it calls it, is VPMU's decoder (host_video.cpp, in the library
#     pinproc uses): it decodes in threads of its own and reads a video where it lies in the set's zip
class _WorkerEnded(BaseException):
    pass

def video_player(kind):
    import ctypes, threading, multiprocessing
    from collections import deque
    if kind != 'ffpyplayer': raise ValueError('no player %r' % kind)
    # VPMU's library beside this file that holds the decoder: ftd2xx.dll on Windows, libvpmu_video.so on Linux
    path = os.path.join(os.path.dirname(_abspath(__file__)), 'ftd2xx.dll' if os.name == 'nt' else 'libvpmu_video.so')
    lib = ctypes.CDLL(path)
    P, I, D = ctypes.c_void_p, ctypes.c_int, ctypes.c_double
    lib.vpmu_video_open.restype, lib.vpmu_video_error.restype = P, ctypes.c_char_p
    lib.vpmu_video_open.argtypes = [P, ctypes.c_ulonglong, ctypes.c_char_p, I, I, I, I]
    lib.vpmu_video_next.argtypes = [P, I, P, P, P, ctypes.POINTER(D), ctypes.POINTER(I)]
    lib.vpmu_video_info.argtypes = [P, ctypes.POINTER(I), ctypes.POINTER(I), ctypes.POINTER(D), ctypes.POINTER(D)]
    lib.vpmu_video_info.restype = None
    lib.vpmu_video_error.argtypes = [P]
    lib.vpmu_video_close.argtypes, lib.vpmu_video_close.restype = [P], None
    WAIT_MS = 5         # the longest a call waits: the thread looks for the game's next command between calls
    LATE = 0.5          # seconds behind its time a video still catches up

    class Image(object):
        """ffpyplayer.pic.Image: a frame in yuv420p"""
        def __init__(self, size, planes):
            self._size, self._planes = size, planes
        def get_size(self): return self._size
        def get_pixel_format(self): return 'yuv420p'
        def get_linesizes(self, keep_align=False): return (self._size[0], self._size[0] // 2, self._size[0] // 2, 0)
        def to_bytearray(self, keep_align=False): return self._planes + [None]

    class MediaPlayer(object):
        """ffpyplayer.player.MediaPlayer for a video without its sound (an, sn). Its frames keep the video's time, as
        there: one is given when it is due, and one whose follower is due too is left out, so a 30 frames a second
        video keeps its speed in a game that shows 24. A video of 24 or fewer gives every frame: the game counts them
        to know the end. The time starts with the first frame taken, not when the video was loaded ahead"""
        def __init__(self, filename, callback=None, loglevel='', ff_opts=None, thread_lib='SDL', audio_sink='SDL',
                     lib_opts=None, **k):
            opts = ff_opts or {}
            self.name, self.v, self.paused, self.ended, self.taken = filename, None, False, False, 0
            self.size = (int(opts.get('x', 1280)) & ~1, int(opts.get('y', 720)) & ~1)
            self.loop = opts.get('loop', 1) == 0
            self.ahead, self.start, self.base, self.last = None, None, 0.0, 0.0
            p = for_read(filename)
            traced('video', p)
            i = SET.entry(p) if SET is not None else None
            at = SET.address(i) if i is not None else None
            if at is not None:
                SET.prefetch(i)
                data, size = at, i.file_size
            else:
                f = builtins.open(filename, 'rb')
                try:
                    self._own = f.read()
                finally:
                    f.close()
                data, size = ctypes.cast(ctypes.c_char_p(self._own), P), len(self._own)
            ext = os.path.splitext(filename)[1][1:].lower().encode('ascii')
            self.v = lib.vpmu_video_open(data, size, ext, self.loop, self.size[0], self.size[1], at is None)
            self._own = None
            if not self.v: note('no decoder for the video %s' % filename)

        def _info(self):
            w, h, fps, length = I(), I(), D(), D()
            lib.vpmu_video_info(self.v, ctypes.byref(w), ctypes.byref(h), ctypes.byref(fps), ctypes.byref(length))
            return w.value, h.value, fps.value, length.value

        def _next(self, wait):
            """the next frame into self.ahead: (its time, its image); False when there is none yet or none any more"""
            if self.ahead is not None: return True
            if self.ended or not self.v: return False
            n = self.size[0] * self.size[1]
            planes = [bytearray(n), bytearray(n // 4), bytearray(n // 4)]
            at, again = D(), I()
            got = lib.vpmu_video_next(self.v, wait, (ctypes.c_char * n).from_buffer(planes[0]),
                                      (ctypes.c_char * (n // 4)).from_buffer(planes[1]),
                                      (ctypes.c_char * (n // 4)).from_buffer(planes[2]), ctypes.byref(at), ctypes.byref(again))
            if got == 0: return False
            if got < 0:
                self.ended = True
                why = lib.vpmu_video_error(self.v)
                if why: note('the video %s: %s' % (self.name, why))
                return False
            if again.value: self.base = self.last + 1.0 / (self._info()[2] or 24.0)   # a new pass, with no gap
            self.last = self.base + at.value
            self.ahead = (self.last, Image(self.size, planes))
            return True

        def get_frame(self, force_refresh=False, show=True, *a):
            if self.paused:
                time.sleep(WAIT_MS / 1000.0)
                return None, 'paused'
            if not self.v or (self.ended and self.ahead is None): return None, 'eof'
            if not self._next(WAIT_MS): return None, ('eof' if self.ended else 0.01)
            now = monotonic()
            if self.start is None: self.start = now - self.ahead[0]
            fps = self._info()[2]
            if fps > 24.5:
                early = self.start + self.ahead[0] - now
                if early < -LATE:       # the machine was paused, not slow: the video goes on where it stood
                    self.start, early = now - self.ahead[0], 0.0
                if early > 0 and not force_refresh:
                    time.sleep(min(early, WAIT_MS / 1000.0))
                    return None, early
                while True:         # late: the newest that is due
                    due, self.ahead = self.ahead, None
                    if not self._next(0) or self.start + self.ahead[0] > now: break
            else:
                due, self.ahead = self.ahead, None
            self.taken += 1
            return (due[1], due[0]), 0.0

        def get_metadata(self):
            w, h, fps, length = self._info()
            if abs(fps * 1.001 - round(fps * 1.001)) < 0.001 and abs(fps - round(fps)) > 0.001:
                rate = (int(round(fps * 1.001)) * 1000, 1001)
            else:
                rate = (int(round(fps * 1000)), 1000)
            return { 'title': '', 'src_vid_size': (w, h), 'sink_vid_size': (0, 0), 'frame_rate': rate, 'duration': length,
                     'src_pix_fmt': 'yuv420p' }

        # the game asks for the start again when a looping video gives it no frame for a while: it starts over by itself
        def seek(self, pts, relative=True, seek_by_bytes='auto', accurate=True): pass
        def set_output_pix_fmt(self, fmt):
            if fmt != 'yuv420p': note('the video %s: no %s, only yuv420p' % (self.name, fmt))
        def set_size(self, width=-1, height=-1): pass
        def set_volume(self, volume): pass
        def set_mute(self, state): pass
        def get_pts(self): return self.last
        def get_pause(self): return self.paused
        def set_pause(self, state): self.paused = bool(state)
        def toggle_pause(self): self.paused = not self.paused
        def close_player(self):
            v, self.v, self.ahead = self.v, None, None
            if v: lib.vpmu_video_close(v)
        def __del__(self):
            self.close_player()

    class Queue(object):
        """multiprocessing.Queue between the game and that thread"""
        def __init__(self, maxsize=0):
            self.max, self.items, self.changed, self.ended = maxsize, deque(), threading.Condition(), False
        def qsize(self): return len(self.items)
        def empty(self):
            if self.ended: raise _WorkerEnded()     # only the worker asks: its process was ended
            return not self.items
        def full(self): return self.max > 0 and len(self.items) >= self.max
        def put(self, item, block=True, timeout=None):
            import Queue as errors
            with self.changed:
                until = None if timeout is None else monotonic() + timeout
                while self.full() and not self.ended:
                    left = 0.05 if until is None else until - monotonic()
                    if not block or left <= 0: raise errors.Full
                    self.changed.wait(min(left, 0.05))
                self.items.append(item)
                self.changed.notify_all()
        def get(self, block=True, timeout=None):
            import Queue as errors
            with self.changed:
                until = None if timeout is None else monotonic() + timeout
                while not self.items:
                    left = 0.05 if until is None else until - monotonic()
                    if not block or left <= 0: raise errors.Empty
                    self.changed.wait(min(left, 0.05))
                item = self.items.popleft()
                self.changed.notify_all()
                return item
        def put_nowait(self, item): self.put(item, False)
        def get_nowait(self): return self.get(False)
        def cancel_join_thread(self): pass
        def join_thread(self): pass
        def close(self): pass

    class Process(threading.Thread):
        """multiprocessing.Process: a thread of the game's own process"""
        def __init__(self, group=None, target=None, name=None, args=(), kwargs=None):
            threading.Thread.__init__(self, None, target, name, args, kwargs or {})
            self.exitcode, self.pid = None, os.getpid()
            self._work, self._queues = (target, args, kwargs or {}), [a for a in args if isinstance(a, Queue)]
        def start(self):
            for q in self._queues: q.ended = False
            threading.Thread.start(self)
        def run(self):
            try:
                self._work[0](*self._work[1], **self._work[2])
                self.exitcode = 0
            except _WorkerEnded:
                self.exitcode = -15
            except BaseException:
                self.exitcode = 1
                note('a worker stopped with an error:\n' + traceback.format_exc())
        def terminate(self):
            for q in self._queues: q.ended = True

    multiprocessing.Process, multiprocessing.Queue = Process, Queue
    multiprocessing.Event = lambda: threading.Event()

    def module(name, **what):
        m = sys.modules[name] = types.ModuleType(name)
        m.__file__ = '<VPMU host>'
        m.__dict__.update(what)
        return m
    def has(name):
        try:
            __import__(name)
            return True
        except ImportError:
            return False
    player = module('ffpyplayer.player', MediaPlayer=MediaPlayer)
    module('ffpyplayer', player=player, __path__=[], version='4.3.0')
    # imported by the same modules, for their other way to play a video, which the game does not take
    if not has('cv2'): module('cv2', __version__='4.1.2')
    if not has('fcntl'): module('fcntl')
    if not has('pkg_resources'):
        module('pkg_resources', parse_version=lambda v: tuple(int(x) for x in re.findall('[0-9]+', v)))
    note("the game's videos: VPMU's decoder in place of ffpyplayer, in a thread of the game's process")


# --- the display link: on another port than the one the game knows (VPMU_PROC_DISPLAY=<port>=<other>), and to a display
# program of the game's own, which may end and another take its place (VPMU_PROC_DISPLAY_OWN=1)
class display_state(object):
    """what the game has told its display that lasts: the objects it made and each one's attributes as last set, in
    their order. Not its sounds, nor its GLOBALS, which the game tells again by itself"""
    def __init__(self):
        import json
        self.json, self.rest, self.made, self.set = json, b'', {}, {}

    def sent(self, data):
        lines = (self.rest + data).split(b'\r\n')
        self.rest = lines.pop()
        for line in lines:
            try:
                for kind, a in self.json.loads(line.decode('utf-8')).items():
                    if kind == 'GLOBALS' or not isinstance(a, dict): continue
                    if kind != 'setAttribute':
                        self.made[a.get('id')] = line
                        continue
                    for k, v in a.items():
                        if k in ('id', 'play', 'stop'): continue
                        self.set.pop((a.get('id'), k), None)
                        self.set[a.get('id'), k] = v
            except (ValueError, AttributeError, TypeError):
                pass

    def again(self):
        self.rest = b''
        return b''.join([m + b'\r\n' for m in self.made.values()]
            + [self.json.dumps({'setAttribute': {k: v, 'id': i}}).encode('ascii') + b'\r\n' for (i, k), v in self.set.items()])


def display_port(spec):
    asked, _, at = spec.partition('=')
    own = os.environ.get('VPMU_PROC_DISPLAY_OWN') == '1' and sys.version_info[0] >= 3
    if not at and not own: return
    import socket
    _connect, _send, _recv = socket.socket.connect, socket.socket.send, socket.socket.recv
    link, state = [None], display_state()
    contained = WINDOWS and os.environ.get('VPMU_CONTAINER') == '1'
    def apart(self, address):
        # Windows tries a connect for 2 s, so the game reaches the display that takes an ended one's place. In Windows'
        # container (src/vpmu_common/vpmu_container.h) a try from before that display listens is never taken, and ends after
        # 20 s: so each try is refused at once here (SIO_TCP_INITIAL_RTO: no SYN again), and there are more for those 2 s
        import ctypes
        once, got, until = ctypes.create_string_buffer(b'\x2c\x01\xfe\x00', 4), ctypes.c_uint32(), monotonic() + 2
        ctypes.WinDLL('ws2_32').WSAIoctl(ctypes.c_size_t(self.fileno()), ctypes.c_uint32(0x98000011), once, 4, None, 0,
                                         ctypes.byref(got), None, None)
        while True:
            try:
                return _connect(self, address)
            except OSError:
                if sys.exc_info()[1].errno != errno.ECONNREFUSED or monotonic() > until: raise
            time.sleep(0.05)
    def connect(self, address):
        if not isinstance(address, tuple) or address[1:2] != (int(asked),) or address[0] not in ('localhost', '127.0.0.1'):
            return _connect(self, address)
        (apart if own and contained else _connect)(self, ('127.0.0.1', int(at or asked)))
        if not own: return
        link[0] = self
        what = state.again()
        if what:
            note('the display is another one now: it is told what the game had set (%d bytes)' % len(what))
            self.sendall(what)
    def send(self, data, *a):
        n = _send(self, data, *a)
        if self is link[0]: state.sent(bytes(data[:n]))
        return n
    def recv(self, *a):
        # When the display program ends the cabinet's Linux closes the link, which the game sees as its end and connects
        # again; Windows resets it, which the game takes for a passing fault and never connects again
        try:
            return _recv(self, *a)
        except OSError:
            if self is not link[0] or sys.exc_info()[1].errno not in (errno.ECONNRESET, errno.ECONNABORTED): raise
            note('the display ended: the game connects again')
            return b''
    socket.socket.connect = connect
    if own: socket.socket.send, socket.socket.recv = send, recv
    if at: note('the display is on port %s, not %s: the game goes there' % (at, asked))


# --- the board's calls the cabinet's pinproc has and pypinproc does not
def i2c_writes():
    try:
        import pinproc
    except ImportError:
        return
    base = pinproc.PinPROC
    if hasattr(base, 'write_i2c_data'): return
    try:
        class PinPROC(base):
            def write_i2c_data(self, address, value):
                """the P3-ROC's I2C bus: address device << 9 | register, value the byte"""
                return self.write_data(7, address, value)
    except TypeError as e:
        note('pinproc: no write_i2c_data (%s)' % e)
        return
    PinPROC.__module__ = base.__module__
    pinproc.PinPROC = PinPROC
    note('pinproc: write_i2c_data(device << 9 | register, byte) is write_data(7, ...), the I2C bus')


def aux_outputs():
    """aux_command_output_primary for a PDB machine: pypinproc returns no command (and sets no exception) for any
    machine but the WPC alphanumeric and Stern ones; the cabinet's builds a PDB machine's as below"""
    try:
        import pinproc
    except ImportError:
        return
    kind = [None]
    base = pinproc.PinPROC
    try:
        class PinPROC(base):
            def __init__(self, machine_type, *args, **kwargs):
                try:
                    kind[0] = pinproc.normalize_machine_type(machine_type)
                except Exception:
                    kind[0] = None
                base.__init__(self, machine_type, *args, **kwargs)
    except TypeError as e:
        note('pinproc: the aux port as pypinproc has it (%s)' % e)
        return
    PinPROC.__module__ = base.__module__
    pinproc.PinPROC = PinPROC
    pdb = getattr(pinproc, 'MachineTypePDB', 7)
    primary = pinproc.aux_command_output_primary

    def aux_command_output_primary(data, extra_data, delay_time):
        if kind[0] != pdb:
            return primary(data=data, extra_data=extra_data, delay_time=delay_time)
        return {'active': True, 'command': 2, 'data': int(data) & 0xff, 'extraData': 0, 'enables': 0,
                'muxEnables': False, 'delayTime': int(delay_time) & 0xffff, 'jumpAddr': 0}   # 2: an output
    pinproc.aux_command_output_primary = aux_command_output_primary
    note('pinproc: a PDB machine\'s aux output commands as the cabinet\'s pinproc makes them')


def resolve(name, default):
    """module.name: that module's; a bare name: the default module's"""
    if '.' in name:
        mod, _, attr = name.rpartition('.')
        return getattr(__import__(mod, fromlist=[attr]), attr)
    return getattr(default, name)


# --- a topper on a USB serial line of its own (VPMU_PROC_STANDINS topper): what the game writes to it goes to VPMU on
#     the board's link, "<token> topper" its first line
TOPPER_PORT = '/dev/ttyUSB0'

class TopperLine(object):
    """pyserial's Serial, as a game uses it that only writes"""
    def __init__(self, port):
        import re, socket
        self.port, self.is_open = port, False
        link = re.match(r'tcp:([0-9.]+):([0-9]+)#([0-9a-f]+)$', os.environ.get('VPMU_PROC_LINK', ''))
        if not link: raise IOError(errno.ENOENT, 'no board link', port)
        self._s = socket.create_connection((link.group(1), int(link.group(2))), 5)
        self._s.sendall(('%s topper\n' % link.group(3)).encode('ascii'))
        self.is_open = True
        note("the topper's line, %s, is VPMU's" % port)
    def write(self, data):
        if not isinstance(data, bytes): data = data.encode('ascii') if hasattr(data, 'encode') else bytes(data)
        self._s.sendall(data)
        return len(data)
    def isOpen(self): return self.is_open
    def flush(self): pass
    def read(self, size=1): return b''
    def close(self):
        if self.is_open: self._s.close()
        self.is_open = False

def topper_line():
    serial = sys.modules['serial']
    real = serial.Serial
    def Serial(port=None, *a, **k):
        return TopperLine(port) if port == TOPPER_PORT else real(port, *a, **k)
    serial.Serial = Serial


# --- the game
def main():
    if not WINDOWS and os.environ.get('VPMU_PROC_LIFELINE'): lifeline(os.environ['VPMU_PROC_LIFELINE'])
    if WINDOWS:
        # Windows gives each program its own timer resolution: without this the game's sleeps and timed waits (time.sleep,
        # a Condition's or a Queue's timeout) last at least a tick of 15.6 ms, which paces its videos too
        try:
            import ctypes
            ctypes.windll.winmm.timeBeginPeriod(1)
        except Exception as e:
            note('timer resolution: %s' % e)
    words = START.split()
    for w in words[:-1]:     # the start-up's environment first, as it sets it before the game is imported
        k, _, v = w.partition('=')
        if k: os.environ[k] = v
    STANDINS.update(x.strip() for x in os.environ.get('VPMU_PROC_STANDINS', '').split(',') if x.strip())
    fields = words[-1].split(':') if words else ['']
    module, function, argument = (fields + ['', ''])[:3]
    as_main = function == '__main__'    # the game's start is the module's __main__, its other fields its words
    import ast
    more = [] if as_main else [ast.literal_eval(x) for x in fields[3:]]
    extra = [p for p in os.environ.get('VPMU_PROC_PATH', '').split(os.pathsep) if p]
    note('start: %s in %s, state %s, Python %s' % (START, CODE, STATE, sys.version.split()[0]))
    SHARED[:] = [os.path.normpath(os.path.join(GAME, *x.strip().replace('\\', '/').split('/')))
                 for x in os.environ.get('VPMU_PROC_IMPORT', '').split(',') if x.strip()]
    sys.path[0:0] = extra + [CODE] + SHARED
    packages = os.path.join(os.path.dirname(sys.executable), 'Lib', 'site-packages')
    if _isdir(packages) and _key(packages) not in [_key(x) for x in sys.path if isinstance(x, _text)]: sys.path.append(packages)
    if SET is not None:
        sys.path_hooks.insert(0, SetImporter)
        sys.path_importer_cache.clear()
        if not _isdir(OVERLAY): _makedirs(OVERLAY)
        _chdir(OVERLAY)     # what the game's C libraries write by a relative path goes with its other writes
        note('the set is one file: the game runs from %s (%d files), nothing unpacked%s'
             % (SET.path, len(SET.files), ', mapped' if SET.base else ''))
    else:
        _chdir(CODE)
    sdl_loaders()   # the set as one file: SDL reads its files from the zip; unpacked: cabinet paths as its folder has them
    standins = STANDINS
    for x in sorted(standins - set(['aux', 'pygame', 'numpy', 'sqlite', 'pywin32', 'multiprocessing', 'pinmame', 'topper'])):
        note('VPMU_PROC_STANDINS: no stand-in %r' % x)
    sys.meta_path[0:0] = [AfterImport('pygame', pygame_sounds, *([pygame_files, pygame_windows] if 'pygame' in standins else []))]
    sys.meta_path.insert(0, AfterImport('numpy', numpy_files) if 'numpy' in standins else Hidden('numpy'))
    if 'sqlite' in standins: sys.meta_path.insert(0, AfterImport('sqlite3', sqlite_paths))
    if 'pywin32' in standins and (WINDOWS or 'pinmame' in standins): win32_standins(WINDOWS and 'pinmame' in standins)
    if 'pinmame' in standins and not WINDOWS: sys.meta_path.insert(0, AfterImport('game.modes.alphanumeric', original_display))
    if 'topper' in standins: sys.meta_path.insert(0, AfterImport('serial', topper_line))
    if not WINDOWS: ssl_standin()
    if 'multiprocessing' in standins: multiprocessing_standins()
    for var, setup in (('VPMU_PROC_CONFIG', cabinet_config), ('VPMU_PROC_FILES', made_files), ('VPMU_PROC_FRAMES', screens),
                       ('VPMU_PROC_DISPLAY', display_port), ('VPMU_PROC_PLAYER', video_player)):
        if os.environ.get(var):
            try:
                setup(os.environ[var])
            except Exception:
                note('%s not set up:\n%s' % (var, traceback.format_exc()))
    i2c_writes()
    if 'aux' in standins: aux_outputs()
    path = os.path.join(CODE, *(module.split('.'))) + '.py'
    sys.argv = [path] + (fields[2:] if as_main else [])
    try:
        if as_main:
            # the cabinet's own start (PyInstaller's): the script run as __main__, with its command line
            f = builtins.open(path, 'rb')
            try:
                source = f.read()
            finally:
                f.close()
            game = types.ModuleType('__main__')
            game.__file__, game.__builtins__ = path, builtins
            sys.modules['__main__'] = game
            # PyInstaller 3 on keeps a script compiled (a marshalled code object, as the set holds it), 2 as its
            # source; source holds no NUL, a code object starts with one in its first fields
            code = (marshal.loads(source) if source[:1] == b'c' and b'\0' in source[:17]
                    else compile(source, path, 'exec'))
            exec(code, game.__dict__)
        else:
            # as a module, so its __main__ block (the cabinet's start-up) does not run
            game = __import__(module, fromlist=['_'] if '.' in module else [])
            start = getattr(game, function)
            start(*([resolve(argument, game)] + more)) if argument else start(*more)
        note('the game returned')
    except SystemExit as e:
        note('the game ended (%s)' % (e.code,))
        raise
    except BaseException:
        note('the game stopped with an error:\n' + traceback.format_exc())
        raise

if __name__ == '__main__':
    main()
