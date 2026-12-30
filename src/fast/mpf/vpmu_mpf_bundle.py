# license:BSD-3-Clause
"""VPMU: an MPF game its maker ships as production bundles (mpf_config.bundle, mpf_mc_config.bundle: MPF's -P), its
board a LISY one.

A bundle is the game's whole config, already loaded and kept as it was on the machine: MPF reads no YAML file with it,
so VPMU's settings cannot go in as one more config file (-c). VPMU's launcher (vpmu_mpf.py) imports this module, in
MPF's process and in MPF-MC's, when VPMU names a bundle game's settings (VPMU_MPF_BUNDLE, a YAML file as the -c one is),
and calls install() before MPF starts. That
  - puts VPMU's settings over the bundle's once MPF has loaded it, with the machine's and MPF's folders as they are here;
  - has the game use the MPF files its maker changed: the set keeps them where the maker's update has them,
    usr/local/lib/python3.8/dist-packages/, and a module there is taken before the kit's own. The kit stays MPF as
    published;
  - stands in for what these games use of the maker's MPF that no update of theirs holds (each part only where the set
    does not have it): see "the maker's MPF";
  - keeps the game on this PC: no connection but to this PC itself, whatever asks for it (its own code, its service menu,
    a package of the kit's), none from outside, no Bluetooth, no other program started (the Linux commands it gives its
    cabinet), no USB stick, and a machine number that is no real network card's.
Nothing of the game is changed.
"""

import importlib.abc
import importlib.machinery
import importlib.util
import logging
import os
import socket
import sys
import types

PACKAGES = ('usr', 'local', 'lib', 'python3.8', 'dist-packages')   # where the maker's update puts its Python files
_notes = []


def _note(text):
    """a line for the process's log, once MPF or MPF-MC has set it up (its config is loaded after that)"""
    _notes.append(text)
    if logging.getLogger().handlers:
        for line in _notes:
            logging.getLogger('vpmu').info('VPMU: %s', line)
        del _notes[:]


# --------------------------------------------------------------------------------------------- the maker's files
class _SetFiles(importlib.abc.MetaPathFinder, importlib.abc.InspectLoader):
    """The Python files in the set, before the kit's own of the same name"""

    def __init__(self, machine):
        self.top = os.path.join(machine, *PACKAGES)
        self.files = {}   # a module's name: (its file, whether it is a package)
        if not os.path.isdir(self.top):
            return
        for folder, _, names in os.walk(self.top):
            for name in names:
                if not name.endswith('.py'):
                    continue
                path = os.path.join(folder, name)
                parts = path[len(self.top) + 1:-3].replace('\\', '/').split('/')
                package = parts[-1] == '__init__'
                self.files['.'.join(parts[:-1] if package else parts)] = (path, package)

    def find_spec(self, fullname, path=None, target=None):
        if fullname not in self.files:
            return None
        file, package = self.files[fullname]
        spec = importlib.util.spec_from_loader(fullname, self, origin=file, is_package=package)
        spec.has_location = True   # its __file__
        if package:
            # the modules the set does not have are the kit's
            own = importlib.machinery.PathFinder.find_spec(fullname, path)
            spec.submodule_search_locations = [os.path.dirname(file)] + list(getattr(own, 'submodule_search_locations', None) or [])
        return spec

    def is_package(self, fullname):
        return self.files[fullname][1]

    def get_source(self, fullname):
        return importlib.util.decode_source(self._read(fullname))

    def get_code(self, fullname):
        return self.source_to_code(self._read(fullname), self.files[fullname][0])

    def _read(self, fullname):
        with open(self.files[fullname][0], 'rb') as f:   # vpmu_set_zip's, for a set that is one file
            return f.read()


class _StandIns(importlib.abc.MetaPathFinder, importlib.abc.Loader):
    """Modules of ours, for those found nowhere else"""

    def __init__(self, modules):
        self.modules = modules

    def find_spec(self, fullname, path=None, target=None):
        return importlib.util.spec_from_loader(fullname, self) if fullname in self.modules else None

    def create_module(self, spec):
        return None

    def exec_module(self, module):
        _note('%s is not in the set: VPMU\'s stands in' % module.__name__)
        self.modules[module.__name__](module)


class _ZipPyc(importlib.machinery.SourcelessFileLoader):
    def get_data(self, path):
        with open(path, 'rb') as f:   # vpmu_set_zip's
            return f.read()


class _ZipPy(importlib.machinery.SourceFileLoader):
    def get_data(self, path):
        with open(path, 'rb') as f:
            return f.read()

    def path_stats(self, path):
        raise OSError   # no __pycache__ is looked for, or written


class _ZipFolder(importlib.abc.PathEntryFinder):
    """The modules in one folder of the set's zip, as Python finds them in a folder"""

    def __init__(self, path):
        self.path = path

    def find_spec(self, fullname, target=None):
        base = os.path.join(self.path, fullname.rpartition('.')[2])
        package = os.path.isdir(base)
        for stem, inside in ((os.path.join(base, '__init__'), [base]), (base, None)):
            if inside and not package:
                continue
            for end, loader in (('.py', _ZipPy), ('.pyc', _ZipPyc)):
                if os.path.isfile(stem + end):
                    return importlib.util.spec_from_file_location(fullname, stem + end, loader=loader(fullname, stem + end),
                                                                  submodule_search_locations=inside)
        if not package:
            return None
        spec = importlib.machinery.ModuleSpec(fullname, None, is_package=True)   # part of a namespace package
        spec.submodule_search_locations = [base]
        return spec


def _code_from_zip(machine):
    """The game's own code (code/, modes/) is imported from the set through vpmu_set_zip. Python's importer for zips would
    take the set first, and finds nothing in one of over 2 GB (it does not know ZIP64, and says nothing)"""
    def hook(path):
        if path != machine and not path.startswith(machine + os.sep):
            raise ImportError
        return _ZipFolder(path)
    sys.path_hooks.insert(0, hook)
    for path in [p for p in sys.path_importer_cache if p.startswith(machine)]:
        del sys.path_importer_cache[path]


# --------------------------------------------------------------------------------------------- the config
def _over(config, ours):
    for key, value in ours.items():
        if isinstance(value, dict) and isinstance(config.get(key), dict):
            _over(config[key], value)
        else:
            config[key] = value


def _mpf_folder():
    import mpf
    return os.path.dirname(os.path.abspath(mpf.__file__))


def _settings(file):
    from mpf.core import config_loader
    from mpf.file_interfaces.yaml_interface import YamlInterface
    loader = config_loader.ProductionConfigLoader
    load_mpf, load_mc = loader.load_mpf_config, loader.load_mc_config
    window = ('window', 'kivy_config')   # MPF-MC's part

    def folders(config):
        # a mode with no files of its own has no folder in an update (the cabinet has it), and MPF-MC wants one
        for mode in config.get_modes():
            folder = os.path.join(config._machine_path, 'modes', mode)
            if not os.path.isdir(folder) and not os.path.isdir(os.path.join(_mpf_folder(), 'modes', mode)):
                os.makedirs(folder)

    def ours(mc):
        return {k: v for k, v in YamlInterface().load(file).items() if (k in window) == mc}

    def load_mpf_config(self):
        config = load_mpf(self)
        config._machine_path = self.machine_path
        config._mpf_path = _mpf_folder()
        folders(config)
        _over(config._machine_config, ours(False))
        _note('the game\'s bundle, with VPMU\'s settings over it: %s' % ', '.join(sorted(ours(False))))
        return config

    def load_mc_config(self):
        config = load_mc(self)
        config._machine_path = self.machine_path
        folders(config)
        _over(config._machine_config, ours(True))
        _note('the game\'s MPF-MC bundle, with VPMU\'s settings over it: %s' % ', '.join(sorted(ours(True))))
        return config

    loader.load_mpf_config, loader.load_mc_config = load_mpf_config, load_mc_config


# --------------------------------------------------------------------------------------------- on this PC only
_refused = set()


def _local(address):
    host = address[0] if isinstance(address, tuple) else address
    if isinstance(host, (bytes, bytearray)):
        host = bytes(host).decode('ascii', 'replace')
    if host in (None, '', 'localhost', '0.0.0.0', '::', '::1') or str(host).startswith('127.'):
        return True
    if host not in _refused:
        _refused.add(host)
        _note('the game has no network: %s is not reached (said once)' % host)
    return False


def _this_pc_only():
    inet = (socket.AF_INET, socket.AF_INET6)
    connect, connect_ex, bind, getaddrinfo = socket.socket.connect, socket.socket.connect_ex, socket.socket.bind, socket.getaddrinfo

    def connect_(self, address):
        if self.family in inet and not _local(address):
            raise OSError('VPMU: the game has no network')
        return connect(self, address)

    def connect_ex_(self, address):
        if self.family in inet and not _local(address):
            return 10013   # WSAEACCES
        return connect_ex(self, address)

    def sendto(self, data, *args):
        if self.family in inet and args and not _local(args[-1]):
            raise OSError('VPMU: the game has no network')
        return socket.SocketType.sendto(self, data, *args)

    def bind_(self, address):
        # what listens on every address of this PC (MPF's and MPF-MC's own line) does on its own alone
        if self.family in inet and address[0] in ('', '0.0.0.0', '::'):
            address = ('127.0.0.1' if self.family == socket.AF_INET else '::1',) + tuple(address[1:])
        return bind(self, address)

    def getaddrinfo_(host, *args, **kwargs):
        if not _local(host):
            raise socket.gaierror('VPMU: the game has no network')
        return getaddrinfo(host, *args, **kwargs)

    def gethostbyname(host):
        if not _local(host):
            raise socket.gaierror('VPMU: the game has no network')
        return '127.0.0.1'

    def gethostbyname_ex(host):
        return host, [], [gethostbyname(host)]

    def gethostbyaddr(host):
        gethostbyname(host)
        return 'localhost', [], ['127.0.0.1']

    def getnameinfo(address, flags):
        return str(address[0]), str(address[1])   # as numbers: no name is asked for

    socket.socket.connect, socket.socket.connect_ex, socket.socket.sendto = connect_, connect_ex_, sendto
    socket.socket.bind = bind_
    socket.getaddrinfo, socket.gethostbyname, socket.gethostbyname_ex = getaddrinfo_, gethostbyname, gethostbyname_ex
    socket.gethostbyaddr, socket.getnameinfo = gethostbyaddr, getnameinfo

    if sys.platform != 'win32':
        return
    # asyncio on Windows connects by ConnectEx, which none of these is
    import asyncio.proactor_events as proactor
    sock_connect = proactor.BaseProactorEventLoop.sock_connect

    async def sock_connect_(self, sock, address):
        if sock.family in inet and not _local(address):
            raise OSError('VPMU: the game has no network')
        return await sock_connect(self, sock, address)
    proactor.BaseProactorEventLoop.sock_connect = sock_connect_


def _asyncio_38():
    """Python 3.8's asyncio on Windows shuts a socket down that may be closed already (WinError 10038), and MPF ends the
    game at any error of asyncio's. Later Pythons do not; nor does this"""
    if sys.platform != 'win32' or sys.version_info >= (3, 9):
        return
    import asyncio.proactor_events as proactor

    def _call_connection_lost(self, exc):
        if self._sock is None:
            return
        try:
            self._protocol.connection_lost(exc)
        finally:
            try:
                self._sock.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
            self._sock.close()
            self._sock = None
            server = self._server
            if server is not None:
                server._detach()
                self._server = None
    proactor._ProactorBasePipeTransport._call_connection_lost = _call_connection_lost


def _no_other_program():
    """No program but the kit's own Python is started (MPF starts MPF-MC). What the game has its cabinet's Linux do (its
    volume, its clock, its Wi-Fi, a copy of its files, a restart) is not done, and reported as done: with nothing to say"""
    import io
    import subprocess
    popen = subprocess.Popen
    said = set()
    pythons = {os.path.normcase(os.path.abspath(p)) for p in (sys.executable, getattr(sys, '_base_executable', None)) if p}

    def name_of(program):
        name = str(program).strip()
        name = name[1:].split('"')[0] if name.startswith('"') else name if os.path.isfile(name) else name.split(' ')[0]
        return name, os.path.normcase(os.path.abspath(name)) in pythons

    def refused(name):
        name = os.path.basename(name) or name
        if name not in said:
            said.add(name)
            _note('the cabinet\'s command "%s" is not run (said once)' % name)

    class Done:
        pid, returncode, stdin = 0, 0, None

        def __init__(self, args, text, out, err):
            self.args = args
            self.said = [('' if text else b'') if to == subprocess.PIPE else None for to in (out, err)]
            self.stdout, self.stderr = [None if s is None else io.StringIO() if text else io.BytesIO() for s in self.said]

        def __enter__(self):
            return self

        def __exit__(self, *exc):
            return False

        def communicate(self, input=None, timeout=None):
            return tuple(self.said)

        def poll(self):
            return 0

        def wait(self, timeout=None):
            return 0

        def send_signal(self, sig):
            pass
        terminate = kill = lambda self: None

    class Popen(popen):
        def __new__(cls, args, *a, **k):
            name, ours = name_of(args[0] if isinstance(args, (list, tuple)) and args else args)
            if ours and not k.get('shell'):
                return super().__new__(cls)
            refused(name)
            text = k.get('text') or k.get('universal_newlines') or k.get('encoding') or k.get('errors')
            return Done(args, text, k.get('stdout'), k.get('stderr'))
    subprocess.Popen = Popen

    def system(command):
        refused(name_of(command)[0])
        return 0
    os.system = system
    if sys.platform != 'win32':
        return
    # what does not go by the above (asyncio's programs, a document or a web page opened)
    import _winapi
    create = _winapi.CreateProcess

    def create_process(program, command, *args):
        name, ours = name_of(program or command)
        if not ours:
            refused(name)
            raise PermissionError('VPMU: the game starts no other program')
        return create(program, command, *args)
    _winapi.CreateProcess = create_process
    os.startfile = lambda path, *args: refused(str(path))


def _no_usb_stick():
    """The service menu looks for updates and pictures on the cabinet's USB stick: /media/, and on Windows c:/Temp, which is
    a folder of the user's own. There is no stick here: nothing is found, so nothing is unpacked over the game"""
    import glob
    iglob = glob.iglob

    def iglob_(pathname, *args, **kwargs):
        if str(pathname).replace('\\', '/').lower().startswith(('c:/temp', '/media/')):
            return iter(())
        return iglob(pathname, *args, **kwargs)
    glob.iglob = iglob_   # glob.glob goes by it


def _bless(m):
    """The Bluetooth server package (bless): its names, no radio"""
    import enum
    m.GATTCharacteristicProperties = enum.IntFlag('GATTCharacteristicProperties', [
        ('broadcast', 1), ('read', 2), ('write_without_response', 4), ('write', 8), ('notify', 16), ('indicate', 32)])
    m.GATTAttributePermissions = enum.IntFlag('GATTAttributePermissions', [
        ('readable', 1), ('writeable', 2), ('read_encryption_required', 4), ('write_encryption_required', 8)])

    class BlessGATTCharacteristic:
        def __init__(self, *args, **kwargs):
            self.value = bytearray()

    class BlessServer:
        def __init__(self, name=None, loop=None, **kwargs):
            self.name, self.read_request_func, self.write_request_func = name, None, None

        async def add_new_service(self, *args, **kwargs):
            pass

        async def add_new_characteristic(self, *args, **kwargs):
            pass

        async def start(self, *args, **kwargs):
            return True

        async def stop(self):
            return True

        def get_characteristic(self, uuid):
            return BlessGATTCharacteristic()

        def update_value(self, service, characteristic):
            return True
    m.BlessGATTCharacteristic, m.BlessServer = BlessGATTCharacteristic, BlessServer


# --------------------------------------------------------------------------------------------- the maker's MPF
# The maker changed MPF 0.55.1 and MPF-MC 0.55.0. An update holds only the files it changes itself, so what a set lacks
# is stood in for here, from what the bundles ask for: each function below looks whether the set has the file first.

def _shaker_interface(m):
    import abc

    class ShakerPlatformInterface(metaclass=abc.ABCMeta):
        """A shaker on a platform (what the maker's own shaker files use of it)"""
        __slots__ = []

        @abc.abstractmethod
        def shake(self, power, duration_ms):
            raise NotImplementedError

        @abc.abstractmethod
        def stop(self):
            raise NotImplementedError

        def reset(self):
            pass

        def set_power_limit(self, power_limit):
            pass

        def set_duration_limit(self, duration_limit):
            pass
    m.ShakerPlatformInterface = ShakerPlatformInterface


def _shaker_device(m):
    from mpf.core.events import event_handler
    from mpf.core.system_wide_device import SystemWideDevice

    class Shaker(SystemWideDevice):
        """A shaker that is not there (these games' own is a coil)"""
        config_section = 'shakers'
        collection = 'shakers'
        class_label = 'shaker'

        def shake(self, power=None, duration_ms=None, **kwargs):
            pass

        def stop(self, **kwargs):
            pass

        @event_handler(1)
        def event_stop(self, **kwargs):
            pass

        @event_handler(2)
        def event_reset(self, **kwargs):
            pass
    m.Shaker = Shaker


def _shaker_player(m):
    from mpf.config_players.device_config_player import DeviceConfigPlayer

    class ShakerPlayer(DeviceConfigPlayer):
        """shaker_player: each shaker shakes at its power for its time"""
        config_file_section = 'shaker_player'
        show_section = 'shakers'

        def play(self, settings, context, calling_context, priority=0, **kwargs):
            for shaker, s in settings.items():
                shaker.shake(power=s.get('power'), duration_ms=s.get('duration_ms'))

        def get_express_config(self, value):
            return dict(duration_ms=value)
    m.ShakerPlayer = ShakerPlayer


def _shaker_platform(m):
    from mpf.core.platform import BasePlatform

    class PinsoundMotionControllerHardwarePlatform(BasePlatform):
        """The shaker's own controller, not there"""

        async def initialize(self):
            pass

        def stop(self):
            pass
    m.PinsoundMotionControllerHardwarePlatform = PinsoundMotionControllerHardwarePlatform


def _keyboard_widget(m):
    from mpfmc.widgets.text_input import MpfTextInput

    class VirtualKeyboardInput(MpfTextInput):
        """The maker's keyboard on the screen, as MPF-MC's own row of letters: the same keys and the same events"""
        widget_type_name = 'virtual_keyboard_input'
    m.VirtualKeyboardInput = VirtualKeyboardInput
    m.widget_classes = [VirtualKeyboardInput]


_STAND_INS = {
    'bless': _bless,
    'mpf.platforms.interfaces.shaker_platform_interface': _shaker_interface,
    'mpf.platforms.pinsound_motion_controller': _shaker_platform,
    'mpf.devices.shaker': _shaker_device,
    'mpf.config_players.shaker_player': _shaker_player,
    'mpfmc.widgets.virtual_keyboard_input': _keyboard_widget,
}


def _now(value, **kwargs):
    """a template's value now; any other as it is"""
    return value.evaluate(kwargs) if hasattr(value, 'evaluate') else value


def _coil_templates(has):
    """a coil's pulse_ms and its powers may be templates (settings.shaker_power): MPF compares them as numbers"""
    if 'mpf.devices.driver' not in has:
        from mpf.devices.driver import Driver
        power, ms = Driver.get_and_verify_pulse_power, Driver.get_and_verify_pulse_ms

        def get_and_verify_pulse_power(self, pulse_power):
            stored = self.config['default_pulse_power']
            if not hasattr(stored, 'evaluate'):
                return power(self, _now(pulse_power))
            self.config['default_pulse_power'] = _now(stored)
            try:
                return power(self, _now(pulse_power))
            finally:
                self.config['default_pulse_power'] = stored
        Driver.get_and_verify_pulse_power = get_and_verify_pulse_power
        Driver.get_and_verify_pulse_ms = lambda self, pulse_ms: ms(self, _now(pulse_ms))
    if 'mpf.config_players.coil_player' not in has:
        from mpf.config_players.coil_player import CoilPlayer
        play = CoilPlayer.play

        def play_(self, settings, context, calling_context, priority=0, **kwargs):
            now = {}
            for coil, entry in settings.items():
                now[coil] = dict(entry)
                for key in ('pulse_ms', 'pulse_power', 'hold_power', 'max_wait_ms'):
                    if key in entry:
                        now[coil][key] = _now(entry[key], **kwargs)
            return play(self, now, context, calling_context, priority, **kwargs)
        CoilPlayer.play = play_


def _playfields(has):
    """autofire coils, drop targets, magnets and shot sequences need not name their playfield"""
    names = ('mpf.devices.autofire', 'mpf.devices.drop_target', 'mpf.devices.magnet', 'mpf.devices.sequence_shot')
    if all(n in has for n in names):
        return
    from mpf.core.device import Device
    validate = Device.validate_and_parse_config

    def validate_and_parse_config(self, config, is_mode_config, debug_prefix=None):
        result = validate(self, config, is_mode_config, debug_prefix)
        if isinstance(result, dict) and 'playfield' in result and result['playfield'] is None and type(self).__module__ not in has:
            playfields = getattr(self.machine, 'playfields', None)
            if playfields and 'playfield' in playfields:
                result['playfield'] = playfields['playfield']
        return result
    Device.validate_and_parse_config = validate_and_parse_config


def _ball_search(has):
    """a playfield's enable_ball_search may be a template"""
    if 'mpf.core.ball_search' in has:
        return
    from mpf.core.ball_search import BallSearch
    enable = BallSearch.enable

    def enable_(self, **kwargs):
        stored = self.playfield.config['enable_ball_search']
        if not hasattr(stored, 'evaluate'):
            return enable(self, **kwargs)
        self.playfield.config['enable_ball_search'] = bool(_now(stored))
        try:
            return enable(self, **kwargs)
        finally:
            self.playfield.config['enable_ball_search'] = stored
    BallSearch.enable = enable_


def _setting_entries(has):
    """a setting has two more fields: its place in the presets, its value's type, which get_setting_type tells"""
    if 'mpf.core.settings_controller' in has:
        return
    from collections import namedtuple
    from mpf.core import settings_controller as sc
    entry = namedtuple('SettingEntry', ['name', 'label', 'sort', 'machine_var', 'default', 'values', 'settingType',
                                        'presetOption', 'key_type'], defaults=('standard', '', 'str'))
    sc.SettingEntry = entry
    add = sc.SettingsController.add_setting

    def add_setting(self, setting):
        if not isinstance(setting, entry):
            setting = entry(*setting)
        raw = (getattr(self, 'config', None) or {}).get(setting.name) or {}
        return add(self, setting._replace(presetOption=setting.presetOption or raw.get('presetOption') or '',
                                          key_type=raw.get('key_type') or setting.key_type))
    sc.SettingsController.add_setting = add_setting
    if not hasattr(sc.SettingsController, 'get_setting_type'):
        sc.SettingsController.get_setting_type = lambda self, setting_name: self._settings[setting_name].key_type


def _no_touch(module):
    """No touch screen and no pen for Kivy: they take over the messages of the thread's active window, which a hidden
    window is not, and fail as the game ends"""
    for name in ('wm_touch', 'wm_pen'):
        module.Config.remove_option('input', name)


def _achievements(has):
    """an achievement has a title, a picture, a text and points; a group a title and a picture, and says which are its own"""
    if 'mpf.devices.achievement' not in has:
        from mpf.devices.achievement import Achievement
        for key in ('titre', 'image', 'description', 'points'):
            if not hasattr(Achievement, key):
                setattr(Achievement, key, property(lambda self, k=key: self.config.get(k)))
    if 'mpf.devices.achievement_group' not in has:
        from mpf.devices.achievement_group import AchievementGroup
        for key in ('titre', 'image'):
            if not hasattr(AchievementGroup, key):
                setattr(AchievementGroup, key, property(lambda self, k=key: self.config.get(k)))
        if not hasattr(AchievementGroup, '_get_achievements'):
            AchievementGroup._get_achievements = lambda self: list(self.config['achievements'] or [])


def _lisy(has):
    """MPF's lisy platform with what these games' coils ask of it: a rest of their own (recycle_ms, which its config
    section lisy_coils has but the platform does not take), a pulse below full power (command 26)"""
    if 'mpf.platforms.lisy.lisy' in has:
        return
    from mpf.platforms.lisy import lisy
    platform, driver = lisy.LisyHardwarePlatform, lisy.LisyDriver
    pulse, recycle, configure = driver.pulse, driver.configure_recycle, platform.configure_driver
    rest = {}   # a coil's number: its config's recycle_ms, which a rule's does not replace

    def pulse_(self, pulse_settings):
        if pulse_settings.power == 1.0:
            return pulse(self, pulse_settings)
        self.platform.send_byte(lisy.LisyDefines.PulseAndEnableSolenoidWithPWM, bytes(
            [self.index, min(int(pulse_settings.duration), 255), int(pulse_settings.power * 255), 0]))
        return None

    def configure_driver(self, config, number, platform_settings):
        ms = (platform_settings or {}).get('recycle_ms')
        if ms is not None:
            rest[int(number)] = ms
        return configure(self, config, number, platform_settings)

    driver.pulse = pulse_
    driver.configure_recycle = lambda self, recycle_time: recycle(self, rest.get(self.index, recycle_time))
    platform.configure_driver = configure_driver
    platform.get_coil_config_section = classmethod(lambda cls: 'lisy_coils')


class _AfterImport(importlib.abc.MetaPathFinder):
    """Calls then(module) once the kit's module of that name has been imported, before whatever imported it goes on"""

    def __init__(self, name, then):
        self.name, self.then = name, then

    def find_spec(self, fullname, path=None, target=None):
        if fullname != self.name:
            return None
        sys.meta_path.remove(self)
        spec = importlib.util.find_spec(fullname)
        run = spec.loader.exec_module

        def exec_module(module):
            run(module)
            self.then(module)
        spec.loader.exec_module = exec_module
        return spec


def _texts(module):
    """MPF-MC's texts: in the language the machine variable names (the game's i18n/locale); a variable that is not there,
    or has no value, shows as nothing; a number's groups are set apart by its number_separator, a space if it names none"""
    import gettext
    Text = module.Text
    catalogs = {}

    def translated(mc, text):
        try:
            language = mc.machine_vars['language']
        except KeyError:
            return text
        if language in (None, '', 'en'):
            return text
        if language not in catalogs:
            catalogs[language] = gettext.translation('messages', os.path.join(mc.machine_path, 'i18n', 'locale'), [language], fallback=True)
        return catalogs[language].gettext(text)

    def value(self, var):
        source, bar, name = var.partition('|')
        try:
            if bar and source == 'machine':
                return self.mc.machine_vars[name]
            if bar and source == 'player':
                return self.mc.player[name] if self.mc.player else None
            if bar and source.startswith('player'):
                return self.mc.player_list[int(source[6:]) - 1][name]
        except (IndexError, KeyError, ValueError):
            return None
        if self.mc.player and self.mc.player.is_player_var(var):
            return self.mc.player[var]
        return self.event_replacements.get(var)

    def update_vars_in_text(self, text):
        for var in self._get_text_vars(text):
            now = value(self, var)
            text = text.replace('(%s)' % var, '' if now is None else str(now))
        self.update_text(text)

    def update_text(self, text):
        if text:
            if self.config['min_digits']:
                text = text.zfill(self.config['min_digits'])
            if self.config['number_grouping']:
                for number in [s for s in text.split() if s.isdigit()]:
                    text = text.replace(number, Text.group_digits(number, self.config.get('number_separator') or ' '))
            if self.config.get('casing') in ('lower', 'upper', 'title', 'capitalize'):
                text = getattr(text, self.config['casing'])()
            text = translated(self.mc, text)
        self._label.text = text
        self._label.texture_update()
        self._draw_widget()
    Text.update_vars_in_text, Text.update_text = update_vars_in_text, update_text


# --------------------------------------------------------------------------------------------- install
def _time_to_start():
    """MPF ends a production game (-P) that has not started within 30 s: enough on the maker's machine, not for the first
    start on a PC, where GStreamer reads all its plugins once and nothing is in Windows' memory yet. It has 5 minutes here;
    MPF's other waits (a ball's eject) are as they were"""
    from mpf.core.utility_functions import Util
    first = Util.first

    def first_(futures, timeout=None, cancel_others=True):
        if timeout == 30 and not cancel_others:   # the start's: the first of them, asked for before the game runs
            Util.first = staticmethod(first)
            timeout = 300
        return first(futures, timeout, cancel_others)
    Util.first = staticmethod(first_)


def install(settings, machine, game):
    """Before MPF or MPF-MC starts. settings: VPMU's YAML file; machine: the set (its zip, once vpmu_set_zip has it as a
    folder, or a folder); game: MPF's process, not MPF-MC's"""
    import uuid
    uuid.getnode = lambda: 0x020000000001   # a number no network card has (locally administered)
    _this_pc_only()
    _asyncio_38()
    _no_other_program()
    _no_usb_stick()
    files = _SetFiles(machine)
    sys.meta_path.insert(0, files)
    if machine.lower().endswith('.zip'):
        _code_from_zip(machine)
    sys.meta_path.append(_StandIns(_STAND_INS))
    has = files.files
    _note('%d Python files of the maker\'s in the set' % len(has))
    _settings(settings)
    if game:
        _time_to_start()
        for part in (_coil_templates, _playfields, _ball_search, _setting_entries, _achievements, _lisy):
            part(has)
    else:
        _setting_entries(has)   # MPF sends its settings to MPF-MC, all their fields
        # MPF-MC plays the videos with GStreamer, which has a sound output of its own; the sound tracks in these games' videos
        # are silent, or played at volume 0. It gets none here, or it would hold this PC's sound device for them
        os.environ['GST_PLUGIN_FEATURE_RANK'] = 'wasapisink:NONE,directsoundsink:NONE'
        sys.meta_path.insert(0, _AfterImport('kivy.config', _no_touch))
        if 'mpfmc.widgets.text' not in has:
            sys.meta_path.insert(0, _AfterImport('mpfmc.widgets.text', _texts))
    return types.SimpleNamespace(files=has)
