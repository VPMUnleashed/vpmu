# license:BSD-3-Clause
"""VPMU: an MPF game's set as one file, its zip, which MPF and MPF-MC run from as it is: nothing is unpacked.

The set is <set>.zip as VPMU's ROM builder makes it: the game's machine folder, every file stored as it is (no
compression), an entry for each folder as well. VPMU gives MPF the zip's path as the machine folder, and its
launcher (vpmu_mpf.py) imports this module first, in MPF's process and in MPF-MC's, with

    VPMU_MPF_ZIP          the set's zip
    VPMU_MPF_ZIP_WRITES   a folder of VPMU's below PinMAME's nvram/<set>/: what the game writes into its machine
                          folder goes there, and is read from there after (the zip is never written)

install() puts functions of ours in place of Python's own file functions (open, os.stat, os.listdir, os.scandir,
os.path's tests...): to them, a path below the zip is a file or folder of a read-only folder, read in place from
a read-only mapping of the zip. Any other path is passed on as it is. The game's working folder is the zip's top, as
mpf is run in the machine folder (the game names some files from there: MPF-MC's bitmap fonts their descriptors):
os.getcwd() says so and a relative path starts there, while the process stays in VPMU's folder (where
multiprocessing's child starts, before this module is there). The game's own modules (its modes' code) are
imported from the zip by Python's zipimport, which needs the zip's folder entries, once MPF puts the machine folder
on sys.path. What MPF-MC's media libraries open themselves (SDL's images, sounds and fonts, GStreamer's streamed
sounds and videos) does not go through Python: native() has vpmu_mpf_zip.dll, beside this file, serve those from
the zip too. The P-ROC games' host does the same for its games (src/proc/host/proc_host.py); this is its part for
Python 3, as MPF has it.
"""

import builtins
import errno
import io
import os
import stat as _st
import struct
import sys
import threading
import zipfile

# Python's own, before install() replaces them
_open = builtins.open
_os_open = os.open
_stat, _lstat, _access = os.stat, os.lstat, os.access
_listdir, _scandir = os.listdir, os.scandir
_mkdir, _rmdir, _remove, _rename, _replace = os.mkdir, os.rmdir, os.remove, os.rename, os.replace
_chmod, _utime = os.chmod, os.utime
_abspath, _realpath = os.path.abspath, os.path.realpath
_chdir, _getcwd = os.chdir, os.getcwd
_isdir, _lexists = os.path.isdir, os.path.lexists
_makedirs = os.makedirs

SET = None          # the set's zip, once install() has opened it
WRITES = None       # where what the game writes in its machine folder goes
CWD = [None]        # the game's working folder (a folder of the zip, at first its top); None: the process's own
NATIVE = [None]     # vpmu_mpf_zip.dll, once native() has loaded it: told when the working folder changes
counts = {'read': 0, 'written': 0, 'missing': 0}
_missed = []
_installed = [False]


_held = []


def _note(s):
    """a line for MPF's log (MPF-MC's, in its process), held until MPF has set its log up; and for the console log"""
    _held.append(s)
    flush()
    try:
        sys.stdout.write('VPMU: %s\n' % s)
        sys.stdout.flush()
    except Exception:  # noqa: MPF-MC's process has no console log
        pass


def flush():
    import logging
    if not _held or not logging.getLogger().handlers:
        return
    log = logging.getLogger('vpmu')
    while _held:
        log.info('VPMU: %s', _held.pop(0))


class SetZip:
    """the set's zip: its files and folders by path (lower case, '/' between parts), a stored file's bytes in place
    in a read-only mapping of the zip"""

    def __init__(self, path):
        import mmap
        self.path = _abspath(path)
        self.key0 = os.path.normcase(self.path)
        self.name = os.path.basename(self.key0)
        self.files, self.dirs, self.at = {}, {'': {}}, {}
        self.lock = threading.Lock()
        self.fp = _open(self.path, 'rb')
        s = os.fstat(self.fp.fileno())
        self.mtime, self.dev = s.st_mtime, s.st_dev
        self.zip = zipfile.ZipFile(self.fp)
        self.packed = 0
        for n, i in enumerate(self.zip.infolist()):
            parts = [x for x in i.filename.replace('\\', '/').split('/') if x]
            if not parts or '..' in parts:
                continue
            folder = i.filename.endswith('/')
            for d in range(len(parts)):
                here = self._k(parts[:d])
                self.dirs.setdefault(here, {})[parts[d].lower()] = parts[d]
                if d < len(parts) - 1 or folder:
                    self.dirs.setdefault(self._k(parts[:d + 1]), {})
            if not folder:
                self.files[self._k(parts)] = (i, n + 1)
                if i.compress_type != 0:
                    self.packed += 1
        self.map = mmap.mmap(self.fp.fileno(), 0, access=mmap.ACCESS_READ)

    @staticmethod
    def _k(parts):
        return '/'.join(parts).lower()

    def key(self, p):
        """an absolute path's key in the zip: '' for the zip itself, None when it is not in it"""
        if self.name not in p.lower():
            return None
        k = os.path.normcase(p)
        if k == self.key0:
            return ''
        if k.startswith(self.key0) and k[len(self.key0)] == '\\':
            return k[len(self.key0) + 1:].replace('\\', '/')
        return None

    def below(self, p):
        """the part of an absolute path below the zip, as it is written (its case kept), '\\' between parts"""
        return p[len(self.path) + 1:]

    def stat(self, k):
        """a file's or a folder's stat, as a read-only file system has it (each with the zip's own time, so a newer
        set is newer); None when the zip has no such file or folder"""
        f = self.files.get(k)
        if f is not None:
            t = self.mtime
            return os.stat_result((0o100444, f[1], self.dev, 1, 0, 0, f[0].file_size, t, t, t),
                                  {'st_file_attributes': _st.FILE_ATTRIBUTE_READONLY | _st.FILE_ATTRIBUTE_ARCHIVE})
        if k in self.dirs:
            t = self.mtime
            return os.stat_result((0o40555, 0, self.dev, 1, 0, 0, 0, t, t, t),
                                  {'st_file_attributes': _st.FILE_ATTRIBUTE_DIRECTORY})
        return None

    def read(self, k):
        i = self.files[k][0]
        if i.compress_type != 0:
            with self.lock:
                return self.zip.read(i)
        at = self.at.get(k)
        if at is None:
            h = self.map[i.header_offset:i.header_offset + 30]
            if h[:4] != b'PK\x03\x04':
                raise OSError(errno.EIO, "the set's zip is damaged at " + i.filename)
            n, e = struct.unpack('<HH', h[26:30])
            at = self.at[k] = i.header_offset + 30 + n + e
        return self.map[at:at + i.file_size]


class SetFile(io.BytesIO):
    """a file of the set's zip, open to read: its bytes, its name and mode"""

    def __init__(self, data, name, mode):
        io.BytesIO.__init__(self, data)
        self.name, self.mode = name, mode


# ------------------------------------------------------------------------------------------------- the paths
def _path(p):
    """a path as a str, if it is one (a str, or what os.fspath makes a str of); else None (a descriptor, bytes)"""
    if isinstance(p, str):
        return p
    if hasattr(p, '__fspath__'):
        q = p.__fspath__()
        return q if isinstance(q, str) else None
    return None


def _abs(q):
    """a path made absolute as the game sees it: a relative one from its working folder"""
    if CWD[0] is not None and not os.path.isabs(q):
        q = os.path.join(CWD[0], q)
    return _abspath(q)


def _where(p):
    """(the path as a str, absolute, when it is in the zip; its key in the zip): the key None for a path that is not in
    the zip, and then the path as it was given"""
    q = _path(p)
    if q is None or SET is None:
        return q, None
    a = _abs(q)
    k = SET.key(a)
    return (a, k) if k is not None else (q, None)


def _written(q):
    """the file or folder the game wrote in place of a path of the zip, if it did; else None"""
    if WRITES is None:
        return None
    w = os.path.join(WRITES, SET.below(q))
    return w if _lexists(w) else None


def _for_write(q, k, keep=False):
    """the path a write to the zip's path q goes to, its folder made; keep: a file of the zip is copied there first
    (an append, r+), so the write adds to it"""
    if WRITES is None:
        raise PermissionError(errno.EACCES, "the set's zip is read-only", q)
    w = os.path.join(WRITES, SET.below(q))
    d = os.path.dirname(w)
    if not _isdir(d):
        _makedirs(d, exist_ok=True)
    if keep and not _lexists(w) and k in SET.files:
        with _open(w, 'wb') as out:
            out.write(SET.read(k))
    counts['written'] += 1
    return w


def _missing(q, k):
    counts['missing'] += 1
    if len(_missed) < 40:
        _missed.append(k)
        _note('not in the set: %s' % k)
    return FileNotFoundError(errno.ENOENT, 'No such file or directory', q)


class _func:
    """A function put in place of one of Python's own. Like Python's own (built in), it is not made a method when
    a class keeps it (tempfile's wrapper keeps os.unlink so)"""

    def __init__(self, f, name):
        self._f, self.__name__ = f, name
        self.__doc__ = getattr(f, '__doc__', None)

    def __call__(self, *a, **k):
        return self._f(*a, **k)

    def __repr__(self):
        return '<VPMU %s>' % self.__name__


# ------------------------------------------------------------------------------------------------- the functions
def _writes(mode):
    return any(c in mode for c in 'wax+')


def open_(file, mode='r', buffering=-1, encoding=None, errors=None, newline=None, closefd=True, opener=None):
    q, k = _where(file)
    if k is None:
        return _open(file, mode, buffering, encoding, errors, newline, closefd, opener)
    if _writes(mode):
        w = _for_write(q, k, keep=('a' in mode or '+' in mode) and 'w' not in mode)
        return _open(w, mode, buffering, encoding, errors, newline, closefd, opener)
    w = _written(q)
    if w is not None:
        return _open(w, mode, buffering, encoding, errors, newline, closefd, opener)
    if k not in SET.files:
        if k in SET.dirs:
            raise PermissionError(errno.EACCES, 'Permission denied', q)
        raise _missing(q, k)
    counts['read'] += 1
    data = SET.read(k)
    if 'b' in mode:
        return SetFile(data, q, mode)
    t = io.TextIOWrapper(SetFile(data, q, 'rb'), encoding=encoding, errors=errors, newline=newline)
    t.mode = mode
    return t


_write_flags = os.O_WRONLY | os.O_RDWR | os.O_APPEND | os.O_CREAT | os.O_TRUNC


def os_open(path, flags, mode=0o777, *a, **k):
    q, key = _where(path)
    if key is None:
        return _os_open(path, flags, mode, *a, **k)
    if flags & _write_flags:
        return _os_open(_for_write(q, key, keep=not flags & os.O_TRUNC), flags, mode, *a, **k)
    w = _written(q)
    if w is not None:
        return _os_open(w, flags, mode, *a, **k)
    if key not in SET.files:
        raise _missing(q, key)
    # a descriptor for a file of the zip: its bytes in a temporary file that goes when it is closed
    import tempfile
    fd, tmp = tempfile.mkstemp(prefix='vpmu-set-')
    try:
        os.write(fd, SET.read(key))
    finally:
        os.close(fd)
    counts['read'] += 1
    _note('a descriptor for %s: a temporary copy' % key)
    return _os_open(tmp, os.O_RDONLY | os.O_BINARY | os.O_TEMPORARY)


def stat_(path, *a, **k):
    q, key = _where(path)
    if key is None:
        return _stat(path, *a, **k)
    w = _written(q)
    if w is not None:
        return _stat(w, *a, **k)
    s = SET.stat(key)
    if s is None:
        return _stat(q, *a, **k)    # its error
    return s


def access_(path, mode, *a, **k):
    q, key = _where(path)
    if key is None:
        return _access(path, mode, *a, **k)
    w = _written(q)
    if w is not None:
        return _access(w, mode, *a, **k)
    return SET.stat(key) is not None   # what the game writes goes elsewhere


def _names(q, key):
    """the names in a folder of the zip and in its written copy; None when neither has that folder"""
    names = None
    if key in SET.dirs:
        names = list(SET.dirs[key].values())
    w = os.path.join(WRITES, SET.below(q)) if WRITES is not None else None
    if w is not None and _isdir(w):
        names = names or []
        have = set(n.lower() for n in names)
        names += [n for n in _listdir(w) if n.lower() not in have]
    return names


def listdir_(path='.'):
    q, key = _where(path)
    if key is None:
        return _listdir(path)
    names = _names(q, key)
    return names if names is not None else _listdir(q)   # its error


class _Entry:
    """os.scandir's entry for a file or folder of the zip"""
    __slots__ = ('name', 'path', '_s')

    def __init__(self, name, path):
        self.name, self.path, self._s = name, path, None

    def __fspath__(self):
        return self.path

    def stat(self, *, follow_symlinks=True):
        if self._s is None:
            self._s = stat_(self.path)
        return self._s

    def is_dir(self, *, follow_symlinks=True):
        try:
            return _st.S_ISDIR(self.stat().st_mode)
        except OSError:
            return False

    def is_file(self, *, follow_symlinks=True):
        try:
            return _st.S_ISREG(self.stat().st_mode)
        except OSError:
            return False

    def is_symlink(self):
        return False

    def is_junction(self):
        return False

    def inode(self):
        return self.stat().st_ino

    def __repr__(self):
        return '<DirEntry %r>' % self.name


class _Scan:
    """os.scandir's iterator, for a folder of the zip"""

    def __init__(self, entries):
        self._it = iter(entries)

    def __iter__(self):
        return self

    def __next__(self):
        return next(self._it)

    def __enter__(self):
        return self

    def __exit__(self, *a):
        self.close()

    def close(self):
        self._it = iter(())


def scandir_(path='.'):
    q, key = _where(path)
    if key is None:
        return _scandir(path)
    names = _names(q, key)
    if names is None:
        return _scandir(q)   # its error
    return _Scan([_Entry(n, os.path.join(q, n)) for n in names])


def mkdir_(path, mode=0o777, *a, **k):
    q, key = _where(path)
    if key is None:
        return _mkdir(path, mode, *a, **k)
    if SET.stat(key) is not None or _written(q) is not None:
        raise FileExistsError(errno.EEXIST, 'File exists', q)
    return _mkdir(_for_write(q, key), mode)


def remove_(path, *a, **k):
    q, key = _where(path)
    if key is None:
        return _remove(path, *a, **k)
    w = _written(q)
    if w is not None:
        return _remove(w)
    if SET.stat(key) is None:
        raise _missing(q, key)
    _note('kept %s: the set is not changed' % key)


def rmdir_(path, *a, **k):
    q, key = _where(path)
    if key is None:
        return _rmdir(path, *a, **k)
    w = _written(q)
    if w is not None and key not in SET.dirs:
        return _rmdir(w)
    _note('kept the folder %s: the set is not changed' % key)


def _moved(real):
    def g(src, dst, *a, **k):
        qs, ks = _where(src)
        qd, kd = _where(dst)
        if ks is None and kd is None:
            return real(src, dst, *a, **k)
        s = (_written(qs) or src) if ks is not None else src
        d = _for_write(qd, kd) if kd is not None else dst
        if ks is not None and s is src:
            # a file of the zip: copied, the zip kept as it is
            if ks not in SET.files:
                raise _missing(qs, ks)
            with _open(d, 'wb') as out:
                out.write(SET.read(ks))
            return None
        return _replace(s, d)
    return g


def _touched(real):
    """chmod, utime: on the game's written copy; a file of the zip is left as it is"""
    def g(path, *a, **k):
        q, key = _where(path)
        if key is None:
            return real(path, *a, **k)
        w = _written(q)
        if w is not None:
            return real(w, *a, **k)
        if SET.stat(key) is None:
            raise _missing(q, key)
    return g


def _test(name, real):
    """os.path's tests: a file or folder of the zip answers as a file system's would"""
    def g(path, *a, **k):
        q, key = _where(path)
        if key is None:
            return real(path, *a, **k)
        try:
            s = stat_(q)
        except (OSError, ValueError):
            if name in ('exists', 'lexists', 'isfile', 'isdir', 'islink'):
                return False
            raise
        if name in ('exists', 'lexists'):
            return True
        if name == 'isfile':
            return _st.S_ISREG(s.st_mode)
        if name == 'isdir':
            return _st.S_ISDIR(s.st_mode)
        if name == 'islink':
            return False
        return getattr(s, 'st_' + name[3:])
    return g


def realpath_(path, *a, **k):
    q, key = _where(path)
    if key is None:
        return _realpath(_abs(q) if q is not None else path, *a, **k)
    return q


def abspath_(path):
    q = _path(path)
    return _abs(q) if q is not None else _abspath(path)


def getcwd_():
    return CWD[0] if CWD[0] is not None else _getcwd()


def getcwdb_():
    return os.fsencode(getcwd_())


def chdir_(path):
    """into a folder of the zip: the game's working folder (the process's stays where it is); else as it is"""
    q, key = _where(path)
    if key is not None:
        if key not in SET.dirs and not (_written(q) and _isdir(_written(q))):
            if key in SET.files:
                raise NotADirectoryError(errno.ENOTDIR, 'Not a directory', q)
            raise _missing(q, key)
        CWD[0] = q
    else:
        _chdir(_abs(q) if q is not None else path)
        CWD[0] = _getcwd()
    if NATIVE[0] is not None:
        NATIVE[0].lib.vpmu_mpf_zip_cwd(CWD[0])


# ------------------------------------------------------------------------------------------------- install
def install(zip_path, writes=None):
    """Python's file functions see the zip as a read-only folder. Once per process"""
    global SET, WRITES
    if _installed[0]:
        return SET
    _installed[0] = True
    SET = SetZip(zip_path)
    WRITES = _abspath(writes) if writes else None
    CWD[0] = SET.path
    if SET.packed:
        _note("the set's zip has %d compressed files, which MPF-MC's media libraries cannot read in place: build the "
              "set again with VPMU's ROM builder" % SET.packed)
    put = {
        'open': _func(open_, 'open'),
        'stat': _func(stat_, 'stat'),
        'lstat': _func(stat_, 'lstat'),
        'access': _func(access_, 'access'),
        'listdir': _func(listdir_, 'listdir'),
        'scandir': _func(scandir_, 'scandir'),
        'mkdir': _func(mkdir_, 'mkdir'),
        'rmdir': _func(rmdir_, 'rmdir'),
        'remove': _func(remove_, 'remove'),
        'unlink': _func(remove_, 'unlink'),
        'rename': _func(_moved(_rename), 'rename'),
        'replace': _func(_moved(_replace), 'replace'),
        'chmod': _func(_touched(_chmod), 'chmod'),
        'utime': _func(_touched(_utime), 'utime'),
        'realpath': _func(realpath_, 'realpath'),
    }
    builtins.open = io.open = put['open']
    os.open = _func(os_open, 'open')
    for name in ('stat', 'lstat', 'access', 'listdir', 'scandir', 'mkdir', 'rmdir', 'remove', 'unlink', 'rename',
                 'replace', 'chmod', 'utime'):
        setattr(os, name, put[name])
    for name in ('exists', 'lexists', 'isfile', 'isdir', 'islink', 'getsize', 'getmtime', 'getatime', 'getctime'):
        setattr(os.path, name, _func(_test(name, getattr(os.path, name)), name))
    os.path.realpath = put['realpath']
    os.path.abspath = _func(abspath_, 'abspath')
    os.getcwd, os.getcwdb, os.chdir = _func(getcwd_, 'getcwd'), _func(getcwdb_, 'getcwdb'), _func(chdir_, 'chdir')
    # multiprocessing's child goes into the parent's working folder before it imports the launcher (and so this):
    # it is given the process's own folder, a real one; the launcher puts it in the zip's top then, as here
    import multiprocessing.spawn as spawn
    prepared = spawn.get_preparation_data

    def get_preparation_data(name):
        d = prepared(name)
        if 'dir' in d:
            d['dir'] = _getcwd()
        return d
    spawn.get_preparation_data = get_preparation_data
    # pathlib, imported already (zipfile imports it), keeps Python's own in its accessor
    pathlib = sys.modules.get('pathlib')
    accessor = getattr(pathlib, '_NormalAccessor', None)
    if accessor is not None:
        for name in ('stat', 'open', 'listdir', 'scandir', 'chmod', 'mkdir', 'unlink', 'rmdir', 'rename', 'replace'):
            if name in vars(accessor):
                setattr(accessor, name, put[name])
        if 'realpath' in vars(accessor):
            accessor.realpath = staticmethod(realpath_)
        if 'getcwd' in vars(accessor):
            accessor.getcwd = os.getcwd
    _note("the set is one file: %s (%d files, %d folders), nothing unpacked, the game's working folder its top; what the "
          "game writes there goes to %s" % (SET.path, len(SET.files), len(SET.dirs) - 1, WRITES or '(nowhere: it is refused)'))
    return SET


# ------------------------------------------------------------------------------------------------- MPF-MC's media
class _Native:
    """vpmu_mpf_zip.dll: the files MPF-MC's media libraries open themselves, served from the zip (see its source)"""

    def __init__(self, dll):
        import ctypes
        self.ctypes = ctypes
        self.lib = ctypes.CDLL(dll)
        self.lib.vpmu_mpf_zip_open.argtypes = [ctypes.c_wchar_p, ctypes.c_wchar_p, ctypes.c_char_p, ctypes.c_int]
        self.lib.vpmu_mpf_zip_preload.argtypes = [ctypes.c_wchar_p, ctypes.c_char_p, ctypes.c_int]
        self.lib.vpmu_mpf_zip_patch.restype = ctypes.c_int
        self.lib.vpmu_mpf_zip_counts.argtypes = [ctypes.POINTER(ctypes.c_ulonglong), ctypes.c_int]
        self.lib.vpmu_mpf_zip_counts.restype = ctypes.c_int
        self.lib.vpmu_mpf_zip_missed.argtypes = [ctypes.c_char_p, ctypes.c_int]
        self.lib.vpmu_mpf_zip_cwd.argtypes = [ctypes.c_wchar_p]
        self.said = None

    def error(self):
        return self.ctypes.create_string_buffer(512)

    def counts(self):
        a = (self.ctypes.c_ulonglong * 8)()
        n = self.lib.vpmu_mpf_zip_counts(a, 8)
        return list(a[:n])

    def report(self, always=False):
        c = self.counts()
        if c == self.said and not always:
            return
        self.said = c
        _note('MPF-MC\'s media from the set\'s zip: SDL %d (%d other files), GStreamer %d (%d other files), %d not in '
              'the set, %d written copies; import entries patched %d' % tuple(c[:7]))
        if c[4]:
            b = self.ctypes.create_string_buffer(4096)
            self.lib.vpmu_mpf_zip_missed(b, len(b))
            for line in b.value.decode('utf-8', 'replace').splitlines():
                _note('not in the set (media): %s' % line)


def native(here):
    """MPF-MC's process: vpmu_mpf_zip.dll (beside this file) serves the zip's files to SDL's loaders and to
    GStreamer's file source. Its import entries are put in place in each module loaded so far and, from now, after
    each extension module Python loads (Kivy's and MPF-MC's bring SDL's libraries in)"""
    if SET is None or sys.platform != 'win32':
        return None
    dll = os.path.join(here, 'vpmu_mpf_zip.dll')
    try:
        n = _Native(dll)
    except OSError as e:
        _note('%s does not load (%s): MPF-MC\'s images, sounds, fonts and videos are not read from the set' % (dll, e))
        return None
    err = n.error()
    if not n.lib.vpmu_mpf_zip_open(SET.path, WRITES, err, len(err)):
        _note('MPF-MC\'s media are not read from the set: %s' % err.value.decode('utf-8', 'replace'))
        return None
    n.lib.vpmu_mpf_zip_cwd(CWD[0])
    NATIVE[0] = n
    # GStreamer loads its plugins as it needs them: its file source's is loaded now, kept loaded, and patched
    gst = os.path.join(sys.prefix, 'share', 'gstreamer', 'bin', 'gstcoreelements.dll')
    if _lexists(gst):
        err = n.error()
        if not n.lib.vpmu_mpf_zip_preload(gst, err, len(err)):
            _note('GStreamer\'s file source is not patched: %s' % err.value.decode('utf-8', 'replace'))
    n.lib.vpmu_mpf_zip_patch()
    import importlib.machinery
    loader = importlib.machinery.ExtensionFileLoader
    created = loader.create_module

    def create_module(self, spec):
        m = created(self, spec)
        n.lib.vpmu_mpf_zip_patch()
        return m
    loader.create_module = create_module

    # no thread of ours (MPF-MC waits for every thread to end before it does): the launcher calls tick() now and then
    import atexit
    atexit.register(lambda: (n.report(always=True), flush()))
    return n


def tick():
    """MPF-MC's process, now and then (the launcher, from its window's pictures): the held lines to MPF-MC's log, and
    the media counts when they changed"""
    flush()
    if NATIVE[0] is not None:
        NATIVE[0].report()
