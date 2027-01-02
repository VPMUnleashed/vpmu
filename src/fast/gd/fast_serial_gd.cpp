// license:BSD-3-Clause

// PinMAME FAST subsystem - the serial ports of a Godot game on official Godot (a GDExtension, vpmu_fast_gd.dll;
// Linux: vpmu_fast_gd.so).
//
// Barrels of Fun build their games' engine as Godot plus one class of their own, SerialPort, which the game opens
// the FAST Neuron's ports with. Official Godot has no such class. This library registers one with the calls the
// game makes - list_ports, open, available, read_str, write_raw and the settings around them - and its ports are
// not serial ports: they are the FAST board's link (VPMU's model, fast_board.h), a loopback TCP connection to
// the library that runs the board, one a bus, each opened with the token the library handed out. A port the
// library did not name does not exist, so the game never reaches a real device.
//
// Official Godot loads it from the extension list in the folder it is started in (--path), so nothing in the
// game's pack changes. The library writes that folder. Environment, from the library:
//   VPMU_FAST_LINKS   "NET=127.0.0.1:<port>;EXP=127.0.0.1:<port>[;MECH=...]": the buses (NET, EXP; the mech board's)
//   VPMU_FAST_TOKEN   the line to send first on each, so the library knows its own child
//   VPMU_FAST_GD_LOG  a file for this library's own lines (optional)
//   VPMU_FAST_FRAMES  the name of the library's frame block (spooky_frames.h): the game's picture goes there (optional)
//   VPMU_FAST_FRAMES_HZ  at most this many pictures a second (optional; default: every frame the game draws)
//   VPMU_FAST_READ    "wait" always reads the picture with the engine's get_image, the graphics card waited for (optional)
//   VPMU_FAST_PARK    1: the game's window out of sight (left of every monitor), never on the taskbar or in front
//
// A Spooky game on Godot (Looney Tunes, Godot 4.1.2) opens its Warden board the same way, through a SerialPort class
// of its makers' engine. For it the Spooky library names the ports instead, as its Unity host has them:
//   VPMU_GD_PORTS     "COM3=tcp:127.0.0.1:<port>@11520#<token>;...": each port the game may open, the link it is,
//                     the line rate it is paced at (@, bytes a second: a UART with a 4 KB buffer) and the token
//                     its link starts with (#)
//   VPMU_GD_SIZE      "1280x720": the game's window that big, whatever its project asks (4.1 takes no --windowed
//                     over a project that opens fullscreen); with VPMU_FAST_PARK
// With VPMU_GD_PORTS the class is the one that game's scripts call: typed methods (Godot 4.1 calls a method on a
// typed variable by pointer, which a method of any arguments does not take), the properties port and baudrate,
// and the signal data_received, which carries what came in once each frame after start_monitoring.
//
// The game also starts Linux programs (sudo sync, mount, iwctl, ...). On Windows each would be looked for on the
// PATH, so the engine's CreateProcessW is answered here: nothing starts, the game hears "not found", and the
// command goes to the log. On Linux the library the engine is started under does that, and has the game draw without a
// window, or keeps its window out of sight (src/spooky/host: spooky_host_linux.c, godot_screen.c).

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <strings.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include <cerrno>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <deque>
#include <initializer_list>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

#include "gdextension_interface.h"
#ifdef _WIN32
#include "../../proc/proc_sound_out.h"
#endif
#include "../../spooky/spooky_frames.h"   // the frame block's layout, as Spooky's host writes it

#ifdef _WIN32
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "user32.lib")
#define VPMU_GD_EXPORT __declspec(dllexport)
#else
#define VPMU_GD_EXPORT __attribute__((visibility("default")))
#endif

namespace {

// ---------------------------------------------------------------------------------------------------- the links' sockets

#ifdef _WIN32
using socket_t = SOCKET;
constexpr socket_t k_none = INVALID_SOCKET;
constexpr int k_send_flags = 0;
void close_socket(socket_t s) { closesocket(s); }
int socket_error() { return WSAGetLastError(); }
bool would_wait(int error) { return error == WSAEWOULDBLOCK; }
void never_waits(socket_t s) { u_long on = 1; ioctlsocket(s, FIONBIO, &on); }
bool same_name(const std::string &a, const std::string &b) { return _stricmp(a.c_str(), b.c_str()) == 0; }
#else
using socket_t = int;
constexpr socket_t k_none = -1;
constexpr int k_send_flags = MSG_NOSIGNAL;   // a link the library closed is an error here, no SIGPIPE
void close_socket(socket_t s) { close(s); }
int socket_error() { return errno; }
bool would_wait(int error) { return error == EAGAIN || error == EWOULDBLOCK || error == EINTR; }
void never_waits(socket_t s) { fcntl(s, F_SETFL, fcntl(s, F_GETFL) | O_NONBLOCK); }
bool same_name(const std::string &a, const std::string &b) { return strcasecmp(a.c_str(), b.c_str()) == 0; }
#endif

// ---------------------------------------------------------------------------------------------------- the log

std::mutex g_log_mutex;
FILE *g_log = nullptr;

void logf(const char *fmt, ...)
{
	std::lock_guard<std::mutex> lock(g_log_mutex);
	if (!g_log) return;
#ifdef _WIN32
	SYSTEMTIME t;
	GetLocalTime(&t);
	std::fprintf(g_log, "%02u:%02u:%02u.%03u ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
#else
	timespec now {};
	clock_gettime(CLOCK_REALTIME, &now);
	tm t {};
	localtime_r(&now.tv_sec, &t);
	std::fprintf(g_log, "%02d:%02d:%02d.%03ld ", t.tm_hour, t.tm_min, t.tm_sec, now.tv_nsec / 1000000);
#endif
	va_list ap;
	va_start(ap, fmt);
	std::vfprintf(g_log, fmt, ap);
	va_end(ap);
	std::fputc('\n', g_log);
	std::fflush(g_log);
}

double clock_ms()
{
	return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// ---------------------------------------------------------------------------------------------------- the engine's API

GDExtensionInterfaceGetProcAddress gp = nullptr;
GDExtensionClassLibraryPtr g_library = nullptr;

// One library for every Godot from 4.1 (an extension made for an older 4.x loads in the newer ones, not the other way):
// each call is looked for in its newest form first, then in its 4.1 form, which later engines keep
GDExtensionInterfaceClassdbRegisterExtensionClass4 classdb_register_class4;   // 4.4
GDExtensionInterfaceClassdbRegisterExtensionClass classdb_register_class1;    // 4.1
GDExtensionInterfaceClassdbRegisterExtensionClassMethod classdb_register_method;
GDExtensionInterfaceClassdbRegisterExtensionClassIntegerConstant classdb_register_constant;
GDExtensionInterfaceClassdbRegisterExtensionClassProperty classdb_register_property;
GDExtensionInterfaceClassdbRegisterExtensionClassSignal classdb_register_signal;
GDExtensionInterfaceClassdbUnregisterExtensionClass classdb_unregister_class;
GDExtensionInterfaceClassdbConstructObject2 classdb_construct_object;   // 4.4's, or 4.1's (the same signature)
GDExtensionInterfaceObjectSetInstance object_set_instance;
GDExtensionInterfaceObjectDestroy object_destroy;
GDExtensionInterfaceStringNameNewWithLatin1Chars string_name_new;   // 4.2; on 4.1 a name is made from a String
GDExtensionInterfaceStringNewWithLatin1Chars string_new_latin1_z;    // 4.1
GDExtensionInterfaceStringNewWithUtf8CharsAndLen string_new_utf8;
GDExtensionInterfaceStringNewWithLatin1CharsAndLen string_new_latin1;
GDExtensionInterfaceStringToUtf8Chars string_to_utf8;
GDExtensionInterfaceVariantGetPtrConstructor variant_ptr_constructor;
GDExtensionInterfaceVariantGetPtrDestructor variant_ptr_destructor;
GDExtensionInterfaceGetVariantFromTypeConstructor variant_from_type_ctor;
GDExtensionInterfaceGetVariantToTypeConstructor variant_to_type_ctor;
GDExtensionInterfaceVariantGetType variant_get_type;
GDExtensionInterfaceVariantNewCopy variant_new_copy;
GDExtensionInterfaceVariantDestroy variant_destroy;
GDExtensionInterfaceVariantCall variant_call;
GDExtensionInterfaceDictionaryOperatorIndex dictionary_index;
GDExtensionInterfacePackedByteArrayOperatorIndexConst pba_index_const;
GDExtensionInterfacePackedByteArrayOperatorIndex pba_index;

GDExtensionVariantFromTypeConstructorFunc from_bool, from_int, from_string, from_dict, from_pba;
GDExtensionTypeFromVariantConstructorFunc to_bool, to_int, to_string, to_pba, to_dict;
GDExtensionPtrDestructor string_dtor, sname_dtor, dict_dtor, pba_dtor;
GDExtensionPtrConstructor dict_ctor, sname_from_string, pba_ctor;

// opaque engine values, sized as Godot 4's (String, StringName, Dictionary: one pointer; PackedByteArray: two)
struct gd_string { void *p = nullptr; };
struct gd_sname { void *p = nullptr; };
struct gd_dict { void *p = nullptr; };
struct gd_pba { void *p[2] = {}; };
struct gd_variant { uint8_t b[24] = {}; };   // a Variant: type word + 16 bytes of data, 8-aligned

gd_sname *sname(const char *s)
{
	// names live as long as the library (static names: Godot keeps a pointer to the text)
	gd_sname *n = new gd_sname;
	if (string_name_new) {
		string_name_new(n, s, 1);
	} else {   // 4.1: StringName(String)
		gd_string text;
		string_new_latin1_z(&text, s);
		const GDExtensionConstTypePtr args[1] = { &text };
		sname_from_string(n, args);
		string_dtor(&text);
	}
	return n;
}

void make_string(gd_string &out, const std::string &s) { string_new_utf8(&out, s.data(), GDExtensionInt(s.size())); }

std::string read_string(const gd_string &s)
{
	const GDExtensionInt n = string_to_utf8(&s, nullptr, 0);
	std::string r(size_t(n), '\0');
	if (n) string_to_utf8(&s, &r[0], n);
	return r;
}

void ret_int(GDExtensionVariantPtr r, int64_t v) { GDExtensionInt x = v; from_int(r, &x); }
void ret_bool(GDExtensionVariantPtr r, bool v) { GDExtensionBool x = v ? 1 : 0; from_bool(r, &x); }
void ret_string(GDExtensionVariantPtr r, const std::string &s, bool bytes)
{
	gd_string str;
	if (bytes) string_new_latin1(&str, s.data(), GDExtensionInt(s.size()));
	else make_string(str, s);
	from_string(r, &str);
	string_dtor(&str);
}

// a PackedByteArray of the bytes as they are (every value, 0-255): made empty, sized by the engine (its resize), filled
// here. (Godot 4.1's String has no Latin-1 buffer: its ASCII one turns each byte past 127 into a space)
void ret_bytes(GDExtensionVariantPtr r, const std::string &s)
{
	gd_pba pba;
	pba_ctor(&pba, nullptr);
	if (!s.empty()) {
		gd_variant v, n, done;
		from_pba(&v, &pba);
		pba_dtor(&pba);
		GDExtensionInt size = GDExtensionInt(s.size());
		from_int(&n, &size);
		const GDExtensionConstVariantPtr a[1] = { &n };
		GDExtensionCallError err{};
		static gd_sname *resize = sname("resize");
		variant_call(&v, resize, a, 1, &done, &err);
		variant_destroy(&done);
		to_pba(&pba, &v);   // the array's only holder once the variant is gone: written in place
		variant_destroy(&v);
		uint8_t *at = err.error == GDEXTENSION_CALL_OK ? pba_index(&pba, 0) : nullptr;
		if (at) memcpy(at, s.data(), s.size());
	}
	from_pba(r, &pba);
	pba_dtor(&pba);
}

int64_t arg_int(GDExtensionConstVariantPtr v) { GDExtensionInt x = 0; to_int(&x, const_cast<GDExtensionVariantPtr>(v)); return x; }
bool arg_bool(GDExtensionConstVariantPtr v)
{
	if (variant_get_type(v) == GDEXTENSION_VARIANT_TYPE_INT) return arg_int(v) != 0;
	GDExtensionBool x = 0; to_bool(&x, const_cast<GDExtensionVariantPtr>(v)); return x != 0;
}
std::string arg_string(GDExtensionConstVariantPtr v)
{
	gd_string s;
	to_string(&s, const_cast<GDExtensionVariantPtr>(v));
	std::string r = read_string(s);
	string_dtor(&s);
	return r;
}
std::vector<uint8_t> arg_bytes(GDExtensionConstVariantPtr v)
{
	std::vector<uint8_t> out;
	if (variant_get_type(v) != GDEXTENSION_VARIANT_TYPE_PACKED_BYTE_ARRAY) return out;
	gd_variant size_ret;
	GDExtensionCallError err{};
	static gd_sname *size_name = sname("size");
	variant_call(const_cast<GDExtensionVariantPtr>(v), size_name, nullptr, 0, &size_ret, &err);
	const int64_t n = err.error == GDEXTENSION_CALL_OK ? arg_int(&size_ret) : 0;
	variant_destroy(&size_ret);
	if (n <= 0) return out;
	gd_pba pba;
	to_pba(&pba, const_cast<GDExtensionVariantPtr>(v));
	const uint8_t *p = pba_index_const(&pba, 0);
	if (p) out.assign(p, p + n);
	pba_dtor(&pba);
	return out;
}

// ---------------------------------------------------------------------------------------------------- the links

struct link_spec { std::string name, host; int port = 0; };

std::vector<link_spec> links()
{
	std::vector<link_spec> out;
	const char *e = std::getenv("VPMU_FAST_LINKS");
	if (!e) return out;
	std::string s = e;
	size_t a = 0;
	while (a < s.size()) {
		size_t b = s.find(';', a);
		if (b == std::string::npos) b = s.size();
		const std::string item = s.substr(a, b - a);
		const size_t eq = item.find('='), colon = item.rfind(':');
		if (eq != std::string::npos && colon != std::string::npos && colon > eq) {
			link_spec l;
			l.name = item.substr(0, eq);
			l.host = item.substr(eq + 1, colon - eq - 1);
			l.port = std::atoi(item.c_str() + colon + 1);
			out.push_back(l);
		}
		a = b + 1;
	}
	return out;
}

// the port names the game is given and which bus each is: the Neuron's USB interfaces, as Windows names them, and
// Barrels of Fun's mech board (an Arduino, USB 2341), given only when the library has its link (Dune, Winchester).
// Its hw_id is both forms the games look for: Dune's "PID=2341:" and Winchester's Windows one, VID_2341 ending MI_00
// (Labyrinth takes any port ending MI_00 as NET: it never has the MECH link). On Linux the games look for the names a
// cabinet has, /dev/ttyACM*, and take the first of them listed as NET and the next as EXP: Labyrinth any of them, Dune and
// Winchester only those that say "FAST Pinball" in their description. The mech board's does not: they find it by its hw_id
struct port_name { const char *port, *bus, *desc, *hw_id; };
const port_name kPorts[] = {
#ifdef _WIN32
	{ "COM5", "NET", "FAST Neuron NET (VPMU)", "USB\\VID_2E8A&PID_103B&MI_00" },
	{ "COM6", "EXP", "FAST Neuron EXP (VPMU)", "USB\\VID_2E8A&PID_103B&MI_02" },
	{ "COM7", "MECH", "Mech board (VPMU)", "USB VID:PID=2341:0043 USB\\VID_2341&PID_0043&MI_00" },
#else
	{ "/dev/ttyACM0", "NET", "FAST Pinball Neuron NET (VPMU)", "USB VID:PID=2E8A:103B" },
	{ "/dev/ttyACM1", "EXP", "FAST Pinball Neuron EXP (VPMU)", "USB VID:PID=2E8A:103B" },
	{ "/dev/ttyACM2", "MECH", "Mech board (VPMU)", "USB VID:PID=2341:0043" },
#endif
};

// a port the game may open: the link it is, the line the link starts with, the rate it is paced at (0: none)
struct port_link { std::string port, host, desc, hw_id, hello; int tcp = 0; double bps = 0; };

// the Spooky library's ports (VPMU_GD_PORTS), its host's form: "COM3=tcp:127.0.0.1:49070@11520#token;..."
bool ports_named() { const char *e = std::getenv("VPMU_GD_PORTS"); return e && *e; }

std::vector<port_link> port_links()
{
	std::vector<port_link> out;
	if (ports_named()) {
		const std::string s = std::getenv("VPMU_GD_PORTS");
		for (size_t a = 0; a < s.size();) {
			size_t b = s.find(';', a);
			if (b == std::string::npos) b = s.size();
			const std::string item = s.substr(a, b - a);
			a = b + 1;
			const size_t eq = item.find('=');
			if (eq == std::string::npos || eq == 0) continue;
			port_link l;
			l.port = item.substr(0, eq);
			std::string rest = item.substr(eq + 1);
			const size_t hash = rest.find('#');
			if (hash != std::string::npos) { l.hello = rest.substr(hash + 1) + "\n"; rest.resize(hash); }
			const size_t at = rest.find('@');
			if (at != std::string::npos) { l.bps = std::atof(rest.c_str() + at + 1); rest.resize(at); }
			if (rest.compare(0, 4, "tcp:") == 0) rest.erase(0, 4);
			const size_t colon = rest.rfind(':');
			if (colon == std::string::npos) continue;
			l.host = rest.substr(0, colon);
			l.tcp = std::atoi(rest.c_str() + colon + 1);
			l.desc = l.port + " (VPMU)";
			out.push_back(l);
		}
		return out;
	}
	const std::vector<link_spec> ls = links();
	const char *tok = std::getenv("VPMU_FAST_TOKEN");
	for (const port_name &p : kPorts)
		for (const link_spec &l : ls)
			if (l.name == p.bus) out.push_back({ p.port, l.host, p.desc, p.hw_id, std::string(tok ? tok : "") + " " + l.name + "\n", l.port, 0 });
	return out;
}

const port_link *link_for_port(const std::vector<port_link> &ls, const std::string &port)
{
	for (const port_link &l : ls)
		if (same_name(l.port, port)) return &l;
	return nullptr;
}

// ---------------------------------------------------------------------------------------------------- a SerialPort

struct serial {
	std::mutex m;            // the game writes EXP from a thread of its own
	GDExtensionObjectPtr self = nullptr;   // the engine's object this is the instance of
	socket_t s = k_none;
	std::string name;
	std::string in;          // read from the link, not yet taken
	int64_t baud = 9600, bytesize = 8, stopbits = 1, parity = 0, flowcontrol = 0;
	bool dtr = false, rts = false;
	uint64_t bytes_in = 0, bytes_out = 0;
	double bps = 0, backlog = 0, stamp = 0;   // the line's pacing: bytes a second, and what is still in its UART

	// a write of n bytes returns once they fit in a 4 KB UART buffer, as the cabinet's driver does
	void pace_locked(size_t n)
	{
		if (bps <= 0) return;
		auto drain = [&] {
			const double now = clock_ms();
			backlog = std::max(0.0, backlog - (now - stamp) / 1000.0 * bps);
			stamp = now;
		};
		drain();
		const double over = backlog + double(n) - 4096.0;
		if (over > 0) {
			std::this_thread::sleep_for(std::chrono::milliseconds(int(over * 1000.0 / bps)));
			drain();
		}
		backlog += double(n);
	}

	void close_locked()
	{
		if (s != k_none) {
			logf("close %s (in %llu, out %llu bytes)", name.c_str(), (unsigned long long)bytes_in, (unsigned long long)bytes_out);
			close_socket(s);
			s = k_none;
		}
		in.clear();
	}
	void pump_locked()
	{
		if (s == k_none) return;
		char buf[16384];
		while (true) {
			const int n = int(recv(s, buf, sizeof(buf), 0));
			if (n > 0) { in.append(buf, size_t(n)); bytes_in += uint64_t(n); continue; }
			if (n == 0) { logf("%s: the board closed the link", name.c_str()); close_locked(); }
			else if (const int e = socket_error(); !would_wait(e)) { logf("%s: recv error %d", name.c_str(), e); close_locked(); }
			break;
		}
	}
};

gd_sname *g_class_name, *g_parent_name;

// the ports between start_monitoring and stop_monitoring (VPMU_GD_PORTS): what comes in on each goes to the game as
// its data_received, once a frame (monitor_pump). Locked before any port's own mutex
std::mutex g_monitor_mutex;
std::vector<serial *> g_monitored;
void monitor(serial *p, bool on);

GDExtensionObjectPtr create_instance(void *, GDExtensionBool)
{
	GDExtensionObjectPtr obj = classdb_construct_object(g_parent_name);
	serial *p = new serial;
	p->self = obj;
	object_set_instance(obj, g_class_name, p);
	return obj;
}
GDExtensionObjectPtr create_instance1(void *userdata) { return create_instance(userdata, 1); }   // 4.1's form

void free_instance(void *, GDExtensionClassInstancePtr instance)
{
	serial *p = static_cast<serial *>(instance);
	monitor(p, false);
	{ std::lock_guard<std::mutex> lock(p->m); p->close_locked(); }
	delete p;
}

// the methods: all take Variants (vararg), so no argument count or type is fixed beyond what the game passes
enum method_id {
	M_LIST_PORTS, M_OPEN, M_CLOSE, M_IS_OPEN, M_AVAILABLE, M_READ_STR, M_READ_RAW, M_WRITE_RAW, M_WRITE_STR, M_FLUSH,
	M_SET_BAUDRATE, M_GET_BAUDRATE, M_SET_BYTESIZE, M_GET_BYTESIZE, M_SET_PARITY, M_GET_PARITY, M_SET_STOPBITS,
	M_GET_STOPBITS, M_SET_FLOWCONTROL, M_GET_FLOWCONTROL, M_SET_DTR, M_SET_RTS, M_START_MONITORING, M_STOP_MONITORING,
	M_SET_PORT, M_GET_PORT, M_COUNT
};

void call(void *userdata, GDExtensionClassInstancePtr instance, const GDExtensionConstVariantPtr *args, GDExtensionInt argc,
	GDExtensionVariantPtr ret, GDExtensionCallError *error)
{
	error->error = GDEXTENSION_CALL_OK;
	const int id = int(reinterpret_cast<intptr_t>(userdata));
	if (id == M_LIST_PORTS) {
		gd_dict d;
		dict_ctor(&d, nullptr);
		const std::vector<port_link> ls = port_links();
		for (const port_link &p : ls) {
			gd_dict details;
			dict_ctor(&details, nullptr);
			const char *keys[2] = { "desc", "hw_id" }, *vals[2] = { p.desc.c_str(), p.hw_id.c_str() };
			for (int k = 0; k < 2; k++) {
				gd_variant kv, vv;
				ret_string(&kv, keys[k], false);
				ret_string(&vv, vals[k], false);
				GDExtensionVariantPtr slot = dictionary_index(&details, &kv);
				variant_destroy(slot);
				variant_new_copy(slot, &vv);
				variant_destroy(&kv);
				variant_destroy(&vv);
			}
			gd_variant kv, vv;
			ret_string(&kv, p.port, false);
			from_dict(&vv, &details);
			GDExtensionVariantPtr slot = dictionary_index(&d, &kv);
			variant_destroy(slot);
			variant_new_copy(slot, &vv);
			variant_destroy(&kv);
			variant_destroy(&vv);
			dict_dtor(&details);
		}
		from_dict(ret, &d);
		dict_dtor(&d);
		logf("list_ports: %d of the board's ports", int(ls.size()));
		return;
	}
	serial *p = static_cast<serial *>(instance);
	if (!p) { error->error = GDEXTENSION_CALL_ERROR_INSTANCE_IS_NULL; return; }
	if (id == M_START_MONITORING || id == M_STOP_MONITORING) {
		// FAST's game reads by its own polls: there the calls change nothing
		if (ports_named()) monitor(p, id == M_START_MONITORING);
		return;
	}
	std::lock_guard<std::mutex> lock(p->m);
	auto need = [&](GDExtensionInt n) {
		if (argc >= n) return true;
		error->error = GDEXTENSION_CALL_ERROR_TOO_FEW_ARGUMENTS;
		error->expected = int32_t(n);
		return false;
	};
	switch (id) {
	case M_OPEN: {
		if (argc >= 1) { const std::string port = arg_string(args[0]); if (!port.empty()) p->name = port; }   // none, "": the port property's
		p->close_locked();
		const std::vector<port_link> ls = port_links();
		const port_link *l = link_for_port(ls, p->name);
		if (!l) { logf("open \"%s\": no such port", p->name.c_str()); ret_int(ret, 19); return; }   // ERR_CANT_OPEN
		const socket_t s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		sockaddr_in a{};
		a.sin_family = AF_INET;
		a.sin_port = htons(uint16_t(l->tcp));
		inet_pton(AF_INET, l->host.c_str(), &a.sin_addr);
		if (s == k_none || connect(s, reinterpret_cast<sockaddr *>(&a), sizeof(a)) != 0) {
			logf("open %s: the board's link %s:%d did not answer (%d)", p->name.c_str(), l->host.c_str(), l->tcp, socket_error());
			if (s != k_none) close_socket(s);
			ret_int(ret, 19);
			return;
		}
		const int nodelay = 1;
		setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&nodelay), sizeof(nodelay));
		if (!l->hello.empty()) send(s, l->hello.data(), int(l->hello.size()), k_send_flags);
		never_waits(s);
		p->s = s;
		p->bps = l->bps;
		p->backlog = 0;
		p->stamp = clock_ms();
		logf("open %s at %s:%d%s", p->name.c_str(), l->host.c_str(), l->tcp, l->bps > 0 ? ", paced" : "");
		ret_int(ret, 0);
		return;
	}
	case M_CLOSE: p->close_locked(); return;
	case M_IS_OPEN: ret_bool(ret, p->s != k_none); return;
	case M_AVAILABLE: p->pump_locked(); ret_int(ret, int64_t(p->in.size())); return;
	case M_READ_STR: case M_READ_RAW: {
		p->pump_locked();
		size_t n = p->in.size();
		if (argc >= 1) { const int64_t want = arg_int(args[0]); if (want >= 0 && size_t(want) < n) n = size_t(want); }
		const std::string out = p->in.substr(0, n);
		p->in.erase(0, n);
		if (id == M_READ_STR) ret_string(ret, out, true);
		else ret_bytes(ret, out);
		return;
	}
	case M_WRITE_RAW: case M_WRITE_STR: {
		if (!need(1)) return;
		std::vector<uint8_t> bytes;
		if (id == M_WRITE_RAW) bytes = arg_bytes(args[0]);
		else { const std::string s = arg_string(args[0]); bytes.assign(s.begin(), s.end()); }
		if (p->s == k_none) { ret_int(ret, 0); return; }
		p->pace_locked(bytes.size());
		size_t done = 0;
		while (done < bytes.size()) {
			const int n = int(send(p->s, reinterpret_cast<const char *>(bytes.data() + done), int(bytes.size() - done), k_send_flags));
			if (n > 0) { done += size_t(n); continue; }
			const int e = socket_error();
			if (would_wait(e)) { std::this_thread::yield(); continue; }
			logf("%s: send error %d", p->name.c_str(), e);
			p->close_locked();
			break;
		}
		p->bytes_out += done;
		ret_int(ret, int64_t(done));
		return;
	}
	case M_FLUSH: return;   // nothing waits in a link's own buffers
	case M_SET_BAUDRATE: if (need(1)) p->baud = arg_int(args[0]); return;
	case M_GET_BAUDRATE: ret_int(ret, p->baud); return;
	case M_SET_BYTESIZE: if (need(1)) p->bytesize = arg_int(args[0]); return;
	case M_GET_BYTESIZE: ret_int(ret, p->bytesize); return;
	case M_SET_PARITY: if (need(1)) p->parity = arg_int(args[0]); return;
	case M_GET_PARITY: ret_int(ret, p->parity); return;
	case M_SET_STOPBITS: if (need(1)) p->stopbits = arg_int(args[0]); return;
	case M_GET_STOPBITS: ret_int(ret, p->stopbits); return;
	case M_SET_FLOWCONTROL: if (need(1)) p->flowcontrol = arg_int(args[0]); return;
	case M_GET_FLOWCONTROL: ret_int(ret, p->flowcontrol); return;
	case M_SET_DTR: if (need(1)) p->dtr = arg_bool(args[0]); return;
	case M_SET_RTS: if (need(1)) p->rts = arg_bool(args[0]); return;
	case M_SET_PORT: if (need(1)) p->name = arg_string(args[0]); return;
	case M_GET_PORT: ret_string(ret, p->name, false); return;
	}
}

void ptrcall_unused(void *, GDExtensionClassInstancePtr, const GDExtensionConstTypePtr *, GDExtensionTypePtr) {}

// A method: its answer's type, and its one argument's (NIL: none) with the value it takes when the game gives none
// (NIL: it must be given). The argument types matter only where the methods are typed (VPMU_GD_PORTS); FAST's are
// of any arguments
constexpr GDExtensionVariantType T_NIL = GDEXTENSION_VARIANT_TYPE_NIL, T_BOOL = GDEXTENSION_VARIANT_TYPE_BOOL,
	T_INT = GDEXTENSION_VARIANT_TYPE_INT, T_STRING = GDEXTENSION_VARIANT_TYPE_STRING, T_DICT = GDEXTENSION_VARIANT_TYPE_DICTIONARY,
	T_BYTES = GDEXTENSION_VARIANT_TYPE_PACKED_BYTE_ARRAY;
struct method_def {
	const char *name; method_id id; GDExtensionVariantType ret; bool is_static;
	GDExtensionVariantType arg = T_NIL; const char *arg_name = nullptr;
	GDExtensionVariantType default_type = T_NIL; int64_t default_int = 0;   // a default: "" for a String, else default_int
};
const method_def kMethods[] = {
	{ "list_ports", M_LIST_PORTS, T_DICT, true },
	{ "open", M_OPEN, T_INT, false, T_STRING, "port", T_STRING },
	{ "close", M_CLOSE, T_NIL, false },
	{ "is_open", M_IS_OPEN, T_BOOL, false },
	{ "available", M_AVAILABLE, T_INT, false },
	{ "read_str", M_READ_STR, T_STRING, false, T_INT, "size", T_INT, -1 },
	{ "read_raw", M_READ_RAW, T_BYTES, false, T_INT, "size", T_INT, -1 },
	{ "write_raw", M_WRITE_RAW, T_INT, false, T_BYTES, "data" },
	{ "write_str", M_WRITE_STR, T_INT, false, T_STRING, "data" },
	{ "flush", M_FLUSH, T_NIL, false },
	{ "set_baudrate", M_SET_BAUDRATE, T_NIL, false, T_INT, "baudrate" },
	{ "get_baudrate", M_GET_BAUDRATE, T_INT, false },
	{ "set_bytesize", M_SET_BYTESIZE, T_NIL, false, T_INT, "bytesize" },
	{ "get_bytesize", M_GET_BYTESIZE, T_INT, false },
	{ "set_parity", M_SET_PARITY, T_NIL, false, T_INT, "parity" },
	{ "get_parity", M_GET_PARITY, T_INT, false },
	{ "set_stopbits", M_SET_STOPBITS, T_NIL, false, T_INT, "stopbits" },
	{ "get_stopbits", M_GET_STOPBITS, T_INT, false },
	{ "set_flowcontrol", M_SET_FLOWCONTROL, T_NIL, false, T_INT, "flowcontrol" },
	{ "get_flowcontrol", M_GET_FLOWCONTROL, T_INT, false },
	{ "set_dtr", M_SET_DTR, T_NIL, false, T_BOOL, "on" },
	{ "set_rts", M_SET_RTS, T_NIL, false, T_BOOL, "on" },
	{ "start_monitoring", M_START_MONITORING, T_NIL, false, T_INT, "interval_us", T_INT, 1000 },
	{ "stop_monitoring", M_STOP_MONITORING, T_NIL, false },
	{ "set_port", M_SET_PORT, T_NIL, false, T_STRING, "port" },
	{ "get_port", M_GET_PORT, T_STRING, false },
};
// the properties, by their methods
struct property_def { const char *name; GDExtensionVariantType type; const char *setter, *getter; };
const property_def kProperties[] = {
	{ "port", T_STRING, "set_port", "get_port" },
	{ "baudrate", T_INT, "set_baudrate", "get_baudrate" },
	{ "bytesize", T_INT, "set_bytesize", "get_bytesize" },
	{ "parity", T_INT, "set_parity", "get_parity" },
	{ "stopbits", T_INT, "set_stopbits", "get_stopbits" },
	{ "flowcontrol", T_INT, "set_flowcontrol", "get_flowcontrol" },
};

// A typed method called by pointer (Godot 4.1 does for a call on a typed variable whose arguments match exactly): its
// argument made a Variant, the call made as any other, its answer put where the caller has a value of its type ready
void ptrcall(void *userdata, GDExtensionClassInstancePtr instance, const GDExtensionConstTypePtr *args, GDExtensionTypePtr r_ret)
{
	const method_def *m = nullptr;
	for (const method_def &d : kMethods) if (intptr_t(d.id) == reinterpret_cast<intptr_t>(userdata)) m = &d;
	if (!m) return;
	gd_variant a, r;   // zeroed: nil
	GDExtensionConstVariantPtr argv[1] = { &a };
	GDExtensionInt argc = 0;
	if (m->arg != T_NIL && args && args[0]) {
		GDExtensionTypePtr in = const_cast<GDExtensionTypePtr>(args[0]);
		switch (m->arg) {
		case T_BOOL: from_bool(&a, in); break;
		case T_INT: from_int(&a, in); break;
		case T_STRING: from_string(&a, in); break;
		case T_BYTES: from_pba(&a, in); break;
		default: break;
		}
		argc = 1;
	}
	GDExtensionCallError err{};
	call(userdata, instance, argv, argc, &r, &err);
	if (r_ret) {
		switch (m->ret) {
		case T_BOOL: to_bool(r_ret, &r); break;
		case T_INT: to_int(r_ret, &r); break;
		case T_STRING: string_dtor(r_ret); to_string(r_ret, &r); break;
		case T_BYTES: pba_dtor(r_ret); to_pba(r_ret, &r); break;
		case T_DICT: dict_dtor(r_ret); to_dict(r_ret, &r); break;
		default: break;
		}
	}
	variant_destroy(&r);
	if (argc) variant_destroy(&a);
}

// ---------------------------------------------------------------------------------------------------- the Linux commands
#ifdef _WIN32

using create_process_w_fn = BOOL (WINAPI *)(LPCWSTR, LPWSTR, LPSECURITY_ATTRIBUTES, LPSECURITY_ATTRIBUTES, BOOL, DWORD, LPVOID, LPCWSTR,
	LPSTARTUPINFOW, LPPROCESS_INFORMATION);
std::atomic<uint64_t> g_commands{0};

BOOL WINAPI no_process(LPCWSTR app, LPWSTR cmd, LPSECURITY_ATTRIBUTES, LPSECURITY_ATTRIBUTES, BOOL, DWORD, LPVOID, LPCWSTR, LPSTARTUPINFOW,
	LPPROCESS_INFORMATION)
{
	const std::wstring w = cmd ? cmd : (app ? app : L"");
	std::string a;
	for (wchar_t c : w) a += c < 128 ? char(c) : '?';
	// never a key in a log: the update's gpg and anything naming a passphrase keep their arguments to themselves
	const size_t pass = a.find("passphrase");
	if (pass != std::string::npos) a = a.substr(0, pass) + "(rest not logged)";
	if (a.find("gpg") != std::string::npos) a = "gpg (arguments not logged)";
	g_commands++;
	logf("the game's command, not run: %s", a.c_str());
	SetLastError(ERROR_FILE_NOT_FOUND);
	return FALSE;
}

// point the engine's own import of CreateProcessW at no_process (the engine's module only: Windows' own DLLs
// keep theirs)
// the engine's import of a call, pointed at ours; the real one in *real when asked. False when the engine imports no such call
bool patch_import(const char *name, void *hook, void **real = nullptr)
{
	HMODULE exe = GetModuleHandleW(nullptr);
	auto *base = reinterpret_cast<uint8_t *>(exe);
	auto *dos = reinterpret_cast<IMAGE_DOS_HEADER *>(base);
	auto *nt = reinterpret_cast<IMAGE_NT_HEADERS *>(base + dos->e_lfanew);
	const IMAGE_DATA_DIRECTORY &dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
	if (!dir.VirtualAddress) return false;
	bool done = false;
	for (auto *imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR *>(base + dir.VirtualAddress); imp->Name; imp++) {
		auto *names = reinterpret_cast<IMAGE_THUNK_DATA *>(base + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
		auto *slots = reinterpret_cast<IMAGE_THUNK_DATA *>(base + imp->FirstThunk);
		for (; names->u1.AddressOfData; names++, slots++) {
			if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
			auto *by_name = reinterpret_cast<IMAGE_IMPORT_BY_NAME *>(base + names->u1.AddressOfData);
			if (std::strcmp(reinterpret_cast<const char *>(by_name->Name), name) != 0) continue;
			DWORD old;
			VirtualProtect(&slots->u1.Function, sizeof(slots->u1.Function), PAGE_READWRITE, &old);
			if (real && !*real) *real = reinterpret_cast<void *>(slots->u1.Function);
			slots->u1.Function = reinterpret_cast<ULONG_PTR>(hook);
			VirtualProtect(&slots->u1.Function, sizeof(slots->u1.Function), old, &old);
			done = true;
		}
	}
	return done;
}

bool guard_processes() { return patch_import("CreateProcessW", reinterpret_cast<void *>(&no_process)); }

// ---------------------------------------------------------------------------------------------------- the scripts not there
// A game's scripts are in its pack, compiled. Whenever the engine compiles one that names another, it also looks for that
// one's source (res://....gd) and its .import, which no pack has, in the folder it was started in: Labyrinth 2.2 million
// times before its first picture, two thirds of its start. So what Windows once said is not there is remembered, and Windows
// is not asked again. Only .gd and .gd.import, and only in this library's own folder, which VPMU makes for the start and puts
// nothing else in. The first file the game itself writes there ends it: from then on Windows is asked each time.

decltype(&GetFileAttributesW) real_GetFileAttributesW;
FILE *(__cdecl *real_wfsopen)(const wchar_t *, const wchar_t *, int);
int *(__cdecl *g_engine_errno)();   // of the C runtime the engine opens files with, which is not this library's
std::wstring g_own_folder;          // with its last backslash
std::mutex g_absent_mutex;
std::unordered_set<std::wstring> *g_absent = nullptr;   // null: nothing is remembered
std::atomic<uint64_t> g_absent_answers{0};

bool in_own_folder(const wchar_t *path)
{
	if (!path) return false;
	if (std::wcsncmp(path, L"\\\\?\\", 4) == 0) path += 4;
	return _wcsnicmp(path, g_own_folder.c_str(), g_own_folder.size()) == 0;
}

bool own_script(const wchar_t *path)
{
	if (!in_own_folder(path)) return false;
	const size_t n = std::wcslen(path);
	return (n > 3 && _wcsicmp(path + n - 3, L".gd") == 0) || (n > 10 && _wcsicmp(path + n - 10, L".gd.import") == 0);
}

bool absent(const wchar_t *path)
{
	std::lock_guard<std::mutex> lock(g_absent_mutex);
	if (!g_absent || !g_absent->count(path)) return false;
	g_absent_answers++;
	return true;
}

DWORD WINAPI h_GetFileAttributesW(LPCWSTR path)
{
	const bool script = own_script(path);
	if (script && absent(path)) {
		SetLastError(ERROR_FILE_NOT_FOUND);
		return INVALID_FILE_ATTRIBUTES;
	}
	const DWORD attributes = real_GetFileAttributesW(path);
	if (script && attributes == INVALID_FILE_ATTRIBUTES) {
		const DWORD error = GetLastError();
		if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) {
			std::lock_guard<std::mutex> lock(g_absent_mutex);
			if (g_absent) g_absent->insert(path);
		}
		SetLastError(error);
	}
	return attributes;
}

FILE *__cdecl h_wfsopen(const wchar_t *path, const wchar_t *mode, int share)
{
	if (mode && mode[0] == L'r') {
		if (own_script(path) && absent(path)) {
			*g_engine_errno() = ENOENT;
			return nullptr;
		}
	} else if (in_own_folder(path)) {
		// before the file is there: what another thread was just told is not there is not remembered after this
		std::lock_guard<std::mutex> lock(g_absent_mutex);
		if (g_absent) logf("the game writes in its own folder: scripts are looked for each time from here on");
		g_absent = nullptr;   // the set is left as it is: once in a process
	}
	return real_wfsopen(path, mode, share);
}

bool remember_absent_scripts()
{
	// pinned: the engine's calls come here until the process ends, after it is done with its extensions too
	HMODULE self = nullptr, runtime = nullptr;
	if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, reinterpret_cast<LPCWSTR>(&h_wfsopen), &self)) return false;
	std::wstring file(32768, L'\0');
	file.resize(GetModuleFileNameW(self, &file[0], DWORD(file.size())));
	if (file.compare(0, 4, L"\\\\?\\") == 0) file.erase(0, 4);
	const size_t slash = file.rfind(L'\\');
	if (slash == std::wstring::npos) return false;
	g_own_folder = file.substr(0, slash + 1);
	if (!patch_import("_wfsopen", reinterpret_cast<void *>(&h_wfsopen), reinterpret_cast<void **>(&real_wfsopen))) return false;
	if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(real_wfsopen), &runtime))
		g_engine_errno = reinterpret_cast<int *(__cdecl *)()>(GetProcAddress(runtime, "_errno"));
	if (!g_engine_errno) return false;   // nothing is remembered, so every call goes on to Windows
	{
		std::lock_guard<std::mutex> lock(g_absent_mutex);
		g_absent = new std::unordered_set<std::wstring>;   // for the process's life
	}
	real_GetFileAttributesW = GetFileAttributesW;
	return patch_import("GetFileAttributesW", reinterpret_cast<void *>(&h_GetFileAttributesW));
}

// ---------------------------------------------------------------------------------------------------- the window, parked
// In VPMU the game's screens go to PinMAME's displays, so its own window must not be seen or take the focus. With
// VPMU_FAST_PARK set, the engine's window ("Engine", Godot's class) is made left of every monitor, kept off the
// taskbar and never activated; wherever the game moves it, it goes back there. It still draws: the engine skips
// drawing only for a minimized window.

decltype(&CreateWindowExW) real_CreateWindowExW;
decltype(&SetWindowPos) real_SetWindowPos;
decltype(&MoveWindow) real_MoveWindow;
decltype(&ShowWindow) real_ShowWindow;
decltype(&SetWindowLongPtrW) real_SetWindowLongPtrW;
HWND g_parked = nullptr;
constexpr DWORD kParkedEx = WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
int g_size_w = 0, g_size_h = 0;   // VPMU_GD_SIZE: the window kept that big (0: as the game has it)

void park_xy(int outer_width, int &x, int &y)
{
	x = GetSystemMetrics(SM_XVIRTUALSCREEN) - (outer_width > 0 && outer_width < 16384 ? outer_width : 4096) - 64;
	y = GetSystemMetrics(SM_YVIRTUALSCREEN);
}

// the window's inside - what the game draws - made the size asked for, whatever its frame: Godot's fullscreen window
// has a border of a pixel (so that other windows may show over it), its windowed one a title bar
void fit_client(HWND hw)
{
	RECT c{}, o{};
	if (g_size_w <= 0 || IsIconic(hw) || !GetClientRect(hw, &c) || !GetWindowRect(hw, &o)) return;
	const int dw = g_size_w - int(c.right - c.left), dh = g_size_h - int(c.bottom - c.top);
	if (dw || dh) real_SetWindowPos(hw, nullptr, 0, 0, int(o.right - o.left) + dw, int(o.bottom - o.top) + dh, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

HWND WINAPI h_CreateWindowExW(DWORD ex, LPCWSTR cls, LPCWSTR name, DWORD style, int x, int y, int w, int h, HWND parent, HMENU menu,
	HINSTANCE inst, LPVOID param)
{
	const bool engine = !g_parked && !parent && HIWORD(reinterpret_cast<uintptr_t>(cls)) && wcscmp(cls, L"Engine") == 0;
	if (engine) {
		ex = (ex | kParkedEx) & ~DWORD(WS_EX_APPWINDOW);
		if (g_size_w > 0) { w = g_size_w; h = g_size_h; }
		park_xy(w == CW_USEDEFAULT ? 0 : w, x, y);
	}
	HWND r = real_CreateWindowExW(ex, cls, name, style, x, y, w, h, parent, menu, inst, param);
	if (engine && r) {
		g_parked = r;
		fit_client(r);
		logf("the game's window parked at %d,%d (%dx%d)", x, y, w, h);
	}
	return r;
}
BOOL WINAPI h_SetWindowPos(HWND hw, HWND after, int x, int y, int cx, int cy, UINT flags)
{
	if (hw && hw == g_parked) {
		if (g_size_w > 0 && !(flags & SWP_NOSIZE)) { cx = g_size_w; cy = g_size_h; }
		if (!(flags & SWP_NOMOVE)) {
			RECT r{};
			GetWindowRect(hw, &r);
			park_xy((flags & SWP_NOSIZE) ? int(r.right - r.left) : cx, x, y);
		}
		flags |= SWP_NOACTIVATE;
		if (after == HWND_TOP || after == HWND_TOPMOST) flags |= SWP_NOZORDER;
	}
	const BOOL ok = real_SetWindowPos(hw, after, x, y, cx, cy, flags);
	if (ok && hw && hw == g_parked) fit_client(hw);
	return ok;
}
BOOL WINAPI h_MoveWindow(HWND hw, int x, int y, int w, int h, BOOL repaint)
{
	if (hw && hw == g_parked) {
		if (g_size_w > 0) { w = g_size_w; h = g_size_h; }
		park_xy(w, x, y);
	}
	const BOOL ok = real_MoveWindow(hw, x, y, w, h, repaint);
	if (ok && hw && hw == g_parked) fit_client(hw);
	return ok;
}
BOOL WINAPI h_ShowWindow(HWND hw, int cmd)
{
	if (hw && hw == g_parked && (cmd == SW_SHOW || cmd == SW_SHOWNORMAL || cmd == SW_SHOWDEFAULT || cmd == SW_RESTORE)) cmd = SW_SHOWNOACTIVATE;
	return real_ShowWindow(hw, cmd);
}
LONG_PTR WINAPI h_SetWindowLongPtrW(HWND hw, int index, LONG_PTR v)
{
	if (hw && hw == g_parked && index == GWL_EXSTYLE) v = (v | kParkedEx) & ~LONG_PTR(WS_EX_APPWINDOW);
	return real_SetWindowLongPtrW(hw, index, v);
}

void park_window()
{
	const char *park = std::getenv("VPMU_FAST_PARK");
	if (!park || !*park || *park == '0') return;
	if (const char *size = std::getenv("VPMU_GD_SIZE")) {
		int w = 0, h = 0;
		if (std::sscanf(size, "%dx%d", &w, &h) == 2 && w >= 64 && h >= 64 && w <= 16384 && h <= 16384) { g_size_w = w; g_size_h = h; }
	}
	real_CreateWindowExW = CreateWindowExW;
	real_SetWindowPos = SetWindowPos;
	real_MoveWindow = MoveWindow;
	real_ShowWindow = ShowWindow;
	real_SetWindowLongPtrW = SetWindowLongPtrW;
	const bool made = patch_import("CreateWindowExW", reinterpret_cast<void *>(&h_CreateWindowExW));
	patch_import("SetWindowPos", reinterpret_cast<void *>(&h_SetWindowPos));
	patch_import("MoveWindow", reinterpret_cast<void *>(&h_MoveWindow));
	patch_import("ShowWindow", reinterpret_cast<void *>(&h_ShowWindow));
	patch_import("SetWindowLongPtrW", reinterpret_cast<void *>(&h_SetWindowLongPtrW));
	logf("the game's window %s%s", made ? "is parked when made" : "NOT parked: the engine imports no CreateWindowExW",
		g_size_w > 0 ? (", kept " + std::to_string(g_size_w) + "x" + std::to_string(g_size_h)).c_str() : "");
}
#endif

// ---------------------------------------------------------------------------------------------------- the picture
// The game draws all its screens in one window (Labyrinth: 1280x1110, its score screen above its playfield's). After
// each frame is drawn (RenderingServer's frame_post_draw) the window's picture is read inside the engine (the root
// viewport's texture, as a screenshot is) into the library's frame block, as 32-bit B G R x rows, top first; the
// library cuts the screens out of it. Calls by name (variant_call), so no method's hash ties this to an engine version.

GDExtensionInterfaceGlobalGetSingleton global_singleton;
GDExtensionVariantFromTypeConstructorFunc from_object, from_sname, from_callable;
GDExtensionPtrConstructor callable_ctor;   // Callable(Object, StringName)
GDExtensionPtrDestructor callable_dtor;

struct gd_callable { void *p[2] = {}; };   // a Callable: 16 bytes

// a Variant this code made, destroyed with it
struct var {
	gd_variant v;
	bool made = false;
	var() = default;
	var(const var &) = delete;
	var &operator=(const var &) = delete;
	~var() { if (made) variant_destroy(&v); }
	GDExtensionVariantPtr ptr() { return &v; }
};
// self.method(): true when it answered something other than null
bool vcall(var &self, gd_sname *method, var &out)
{
	GDExtensionCallError err{};
	variant_call(self.ptr(), method, nullptr, 0, out.ptr(), &err);
	out.made = true;
	return err.error == GDEXTENSION_CALL_OK && variant_get_type(out.ptr()) != GDEXTENSION_VARIANT_TYPE_NIL;
}

spooky_frames::Mapping g_frames;
gd_sname *g_frames_class;
GDExtensionObjectPtr g_engine_singleton = nullptr, g_frames_hook = nullptr;
double g_frame_every_ms = 0;
uint64_t g_pictures = 0, g_picture_us = 0, g_stats_from_ms = 0, g_drawn = 0;   // g_drawn: the frames the game drew
bool g_picture_problem_logged = false;

void picture_problem(const char *what)
{
	if (g_picture_problem_logged) return;
	g_picture_problem_logged = true;
	logf("the picture: %s (said once)", what);
}

// n pixels, R G B or R G B A, to the block's B G R x. The four-byte one by whole words, which compilers make vectors of
void to_bgrx(uint8_t *dst, const uint8_t *src, size_t n, int bpp)
{
	if (bpp == 4) for (size_t i = 0; i < n; i++) {
		uint32_t v;
		memcpy(&v, src + i * 4, 4);
		v = (v & 0xffu) << 16 | (v & 0xff00u) | (v >> 16 & 0xffu);
		memcpy(dst + i * 4, &v, 4);
	}
	else for (size_t i = 0; i < n; i++, src += 3, dst += 4) {
		dst[0] = src[2];
		dst[1] = src[1];
		dst[2] = src[0];
		dst[3] = 0;
	}
}

// one more picture is in the block, after so many ms of the engine's thread
void count_picture(double ms, int64_t width, int64_t height, const char *how)
{
	g_pictures++;
	g_picture_us += uint64_t(ms * 1000.0);
	if (g_pictures == 1) logf("the picture: %lldx%lld, %s, into the library's block", (long long)width, (long long)height, how);
	if (g_pictures % 600 == 0) {
		const double now = clock_ms();
		logf("the picture: %llu so far, %.2f ms each to read and copy, %.1f a second", (unsigned long long)g_pictures,
			double(g_picture_us) / 600.0 / 1000.0, 600.0 * 1000.0 / (now - double(g_stats_from_ms)));
		logf("the picture: the game drew %.1f frames a second", double(g_drawn) * 1000.0 / (now - double(g_stats_from_ms)));
		g_drawn = 0;
		g_picture_us = 0;
		g_stats_from_ms = uint64_t(now);
	}
}

// Read without waiting (a game drawn with Vulkan, Godot 4.4 on): get_image stops the engine until the graphics
// card has drawn the frame, then has it converted to RGB. RenderingDevice's texture_get_data_async instead has the card
// copy the picture behind the frame, and calls back with its bytes as they are when the engine next comes to that frame's
// turn (its queue is two frames long), the card long done. When it cannot be done, get_image is used and the log says why.
// Windows also keeps get_image for a game that draws about as many frames as there are pictures: two frames late is 33 ms
// for Winchester (60 a second), which has the time to wait (8 ms), and under 10 ms for Labyrinth and Dune (some 240).
bool ocall(GDExtensionObjectPtr obj, gd_sname *method, std::initializer_list<GDExtensionConstVariantPtr> args, var &out);
extern GDExtensionTypeFromVariantConstructorFunc to_object;
bool since(uint32_t minor);
GDExtensionInterfaceCallableCustomCreate2 callable_custom_create2;
void picture_read(GDExtensionConstVariantPtr bytes);

// What the engine calls with a picture's bytes: a function of this library, not a method of g_frames_hook. Pictures still on
// their way when the game closes come after the extension is done, while the engine puts its renderer away: a release build
// does not look whether a method's object is still there and crashes, but it asks this one whether it may be called
void read_call(void *, const GDExtensionConstVariantPtr *args, GDExtensionInt count, GDExtensionVariantPtr, GDExtensionCallError *error)
{
	error->error = GDEXTENSION_CALL_OK;
	if (count == 1) picture_read(args[0]);
}
GDExtensionBool read_valid(void *) { return g_frames_hook != nullptr; }
struct asked { int64_t width, height; double at, ms; };
std::deque<asked> g_asked;   // the pictures on their way, oldest first
enum { READ_UNTRIED, READ_ASYNC, READ_WAITING } g_read = READ_UNTRIED;

#ifndef __linux__
int g_rate = 0;   // the frames a second the game draws: the most in one of its first five seconds; 0 until they are over

void measure_rate(double now)
{
	static double from = 0;
	static int frames = 0, most = 0, seconds = 0;
	if (g_rate) return;
	if (!from) { from = now; return; }
	frames++;
	if (now - from < 1000) return;
	most = std::max(most, int(frames * 1000.0 / (now - from) + 0.5));
	from = now;
	frames = 0;
	if (++seconds == 5) g_rate = std::max(most, 1);
}
#endif

bool read_waiting(const char *why)
{
	g_read = READ_WAITING;
	g_asked.clear();   // one that comes after all is older than what get_image gives
	logf("the picture: read with the graphics card waited for: %s", why);
	return false;
}

// the root window's picture asked for; false when get_image is to be used
bool ask_picture(var &root, double start)
{
	static GDExtensionObjectPtr rs = nullptr, rd = nullptr;
	static int64_t known = 0, width = 0, height = 0;
	if (g_read == READ_WAITING) return false;
	var out;
	if (g_read == READ_UNTRIED && !rd) {
		const char *how = std::getenv("VPMU_FAST_READ");
		if (how && std::strcmp(how, "wait") == 0) return read_waiting("VPMU_FAST_READ=wait");
		if (!since(4) || !callable_custom_create2) return read_waiting("this Godot has no other way (4.4 on)");
		rs = global_singleton(sname("RenderingServer"));
		if (!rs || !to_object || !ocall(rs, sname("get_rendering_device"), {}, out)
			|| variant_get_type(out.ptr()) != GDEXTENSION_VARIANT_TYPE_OBJECT) return read_waiting("no RenderingDevice (the game draws with OpenGL)");
		to_object(&rd, out.ptr());
		if (!rd) return read_waiting("no RenderingDevice (the game draws with OpenGL)");
	}
	if (g_read == READ_UNTRIED) {
#ifndef __linux__
		if (!g_rate) return false;   // get_image until the game's rate is known, then one way for good
		char why[128];
		snprintf(why, sizeof why, "the game draws %d frames a second, a picture would else come two of them (%d ms) late", g_rate, 2000 / g_rate);
		if (g_rate < 100) return read_waiting(why);   // 100: two frames are 20 ms
		logf("the picture: from now on read without waiting for the graphics card: the game draws %d frames a second, two of them are %d ms", g_rate, 2000 / g_rate);
#endif
		g_read = READ_ASYNC;
	}
	if (g_asked.size() > 8) return read_waiting("the pictures asked for do not come");
	static gd_sname *get_viewport_rid = sname("get_viewport_rid"), *viewport_get_texture = sname("viewport_get_texture"),
		*texture_get_rd_texture = sname("texture_get_rd_texture"), *get_id = sname("get_id"),
		*texture_get_format = sname("texture_get_format"), *get_format = sname("get_format"), *get_width = sname("get_width"),
		*get_height = sname("get_height"), *texture_get_data_async = sname("texture_get_data_async");
	var viewport, texture, picture, id;
	if (!vcall(root, get_viewport_rid, viewport) || !ocall(rs, viewport_get_texture, { viewport.ptr() }, texture)
		|| !ocall(rs, texture_get_rd_texture, { texture.ptr() }, picture) || !vcall(picture, get_id, id)) return read_waiting("the window has no texture");
	const int64_t now = arg_int(id.ptr());
	if (!now) return read_waiting("the window's texture is not on the card");
	if (now != known) {   // the first, or the window made another size
		var format, kind, w, h;
		if (!ocall(rd, texture_get_format, { picture.ptr() }, format) || !vcall(format, get_format, kind) || !vcall(format, get_width, w)
			|| !vcall(format, get_height, h)) return read_waiting("the window's texture does not say what it is");
		if (arg_int(kind.ptr()) != 36) return read_waiting("the window's texture is not 8-bit RGBA");   // DATA_FORMAT_R8G8B8A8_UNORM
		known = now;
		width = arg_int(w.ptr());
		height = arg_int(h.ptr());
	}
	gd_callable callable;
	GDExtensionCallableCustomInfo2 info{};
	info.token = g_library;
	info.call_func = read_call;
	info.is_valid_func = read_valid;
	callable_custom_create2(&callable, &info);
	var layer, cv, error;
	ret_int(layer.ptr(), 0);
	layer.made = true;
	from_callable(cv.ptr(), &callable);
	cv.made = true;
	callable_dtor(&callable);
	g_asked.push_back({ width, height, start, 0 });
	if (!ocall(rd, texture_get_data_async, { picture.ptr(), layer.ptr(), cv.ptr() }, error) || arg_int(error.ptr()) != 0) {
		g_asked.pop_back();
		return read_waiting("the engine refused to copy it");
	}
	g_asked.back().ms = clock_ms() - start;
	return true;
}

#ifdef __linux__
// The cabinet's screen holds the game at its 60 frames a second. Here no screen does (no vsync: ../../spooky/
// godot_screen_mode.h), and the rate on the engine's command line is gone once the game sets one of its own: Looney Tunes
// then draws some 300 a second, on the card VPX draws with. So a rate above 60, or none, is made 60 again
// (Windows: the screen holds it, and held at 60 as well Labyrinth spares the card 3 % but its pictures come 33 ms after
// they were drawn, not 10: VPX's own frames are no better for it)
void hold_rate()
{
	static gd_sname *get_max_fps = sname("get_max_fps"), *set_max_fps = sname("set_max_fps");
	static bool said = false;
	var rate, sixty, none;
	if (!ocall(g_engine_singleton, get_max_fps, {}, rate)) return;
	const int64_t now = arg_int(rate.ptr());
	if (now > 0 && now <= 60) return;
	ret_int(sixty.ptr(), 60);
	sixty.made = true;
	const bool held = ocall(g_engine_singleton, set_max_fps, { sixty.ptr() }, none);
	if (!said) logf("the game's own frame rate (%lld, 0: as many as it can)%s", (long long)now, held ? ": held at 60, as the cabinet's screen does" : " stays");
	said = true;
}
#endif

// a picture asked for is here: R G B A rows, top first
void picture_read(GDExtensionConstVariantPtr bytes)
{
	if (g_asked.empty()) return;
	const asked a = g_asked.front();
	g_asked.pop_front();
	spooky_frames::Header *h = g_frames.header();
	if (!h || variant_get_type(bytes) != GDEXTENSION_VARIANT_TYPE_PACKED_BYTE_ARRAY) return;
	const double start = clock_ms();
	static gd_sname *size = sname("size");
	var n;
	GDExtensionCallError err{};
	variant_call(const_cast<GDExtensionVariantPtr>(bytes), size, nullptr, 0, n.ptr(), &err);
	n.made = true;
	if (err.error != GDEXTENSION_CALL_OK || arg_int(n.ptr()) != a.width * a.height * 4) { picture_problem("its bytes are not its size"); return; }
	gd_pba pba;
	to_pba(&pba, const_cast<GDExtensionVariantPtr>(bytes));
	const uint8_t *src = pba_index_const(&pba, 0);
	spooky_frames::Writer writer(h);
	uint8_t *dst = src ? writer.begin(uint32_t(a.width), uint32_t(a.height), uint32_t(a.width) * 4, 0) : nullptr;
	if (dst) {
		to_bgrx(dst, src, size_t(a.width) * size_t(a.height), 4);
		writer.commit();
	} else picture_problem(src ? "it does not fit the library's block" : "its bytes are not readable");
	pba_dtor(&pba);
	if (!dst) return;
	static double late = 0;
	static int read = 0;
	const double end = clock_ms();
	late += end - a.at;
	read++;
	count_picture(a.ms + end - start, a.width, a.height, "read without waiting for the graphics card");
	if (g_pictures % 600 == 0) { logf("the picture: in the block %.1f ms after it was asked for", late / read); late = read = 0; }
}

void take_picture()
{
	spooky_frames::Header *h = g_frames.header();
	if (!h || !g_engine_singleton) return;
	const double start = clock_ms();
#ifdef __linux__
	if (g_drawn % 60 == 0) hold_rate();
#else
	measure_rate(start);
#endif
	g_drawn++;
	// paced by a schedule, not by the time since the last one: a game that draws a little faster than the pace would have
	// every second frame of its left out, so half the pace
	static double due = 0;
	if (g_frame_every_ms > 0) {
		if (start < due) return;
		due = std::max(due + g_frame_every_ms + 0.5, start);   // + 0.5: the pace itself (start_pictures takes it off)
	}
	static gd_sname *get_main_loop = sname("get_main_loop"), *get_root = sname("get_root"), *get_texture = sname("get_texture"),
		*get_image = sname("get_image"), *get_width = sname("get_width"), *get_height = sname("get_height"),
		*get_format = sname("get_format"), *get_data = sname("get_data");
	var engine, tree, root, texture, image, w, hgt, fmt, data;
	from_object(engine.ptr(), &g_engine_singleton);
	engine.made = true;
	if (!vcall(engine, get_main_loop, tree) || !vcall(tree, get_root, root)) return;   // not yet
	if (ask_picture(root, start)) return;
	if (!vcall(root, get_texture, texture) || !vcall(texture, get_image, image)) { picture_problem("the window gives no image"); return; }
	if (!vcall(image, get_width, w) || !vcall(image, get_height, hgt) || !vcall(image, get_format, fmt) || !vcall(image, get_data, data)) {
		picture_problem("the image gives no size or bytes");
		return;
	}
	const int64_t width = arg_int(w.ptr()), height = arg_int(hgt.ptr()), format = arg_int(fmt.ptr());
	const int bpp = format == 5 ? 4 : format == 4 ? 3 : 0;   // Image.FORMAT_RGBA8, FORMAT_RGB8
	if (!bpp || width <= 0 || height <= 0) { picture_problem("the image is not 8-bit RGB(A)"); return; }
	gd_pba pba;
	to_pba(&pba, data.ptr());
	const uint8_t *src = pba_index_const(&pba, 0);
	spooky_frames::Writer writer(h);
	uint8_t *dst = src ? writer.begin(uint32_t(width), uint32_t(height), uint32_t(width) * 4, 0) : nullptr;
	if (dst) {
		to_bgrx(dst, src, size_t(width) * size_t(height), bpp);
		writer.commit();
	} else picture_problem(src ? "it does not fit the library's block" : "its bytes are not readable");
	pba_dtor(&pba);
	if (!dst) return;
	count_picture(clock_ms() - start, width, height, format == 5 ? "format 5" : "format 4");
}

// the object RenderingServer's frame_post_draw calls: a class of this library's, with one method
GDExtensionObjectPtr frames_create(void *, GDExtensionBool)
{
	static gd_sname *object_name = sname("Object");
	GDExtensionObjectPtr obj = classdb_construct_object(object_name);
	static int instance;
	object_set_instance(obj, g_frames_class, &instance);
	return obj;
}
GDExtensionObjectPtr frames_create1(void *userdata) { return frames_create(userdata, 1); }
void frames_free(void *, GDExtensionClassInstancePtr) {}
void hook_frames();
// _vpmu_frame (userdata 0) after each frame; _vpmu_start (1) once, deferred to the engine's first loop
void frames_call(void *userdata, GDExtensionClassInstancePtr, const GDExtensionConstVariantPtr *args, GDExtensionInt count,
	GDExtensionVariantPtr, GDExtensionCallError *error)
{
	error->error = GDEXTENSION_CALL_OK;
	(void)args;
	(void)count;
	if (userdata) hook_frames();
	else take_picture();
}

void register_class(gd_sname *name, gd_sname *parent, GDExtensionClassCreateInstance2 create, GDExtensionClassCreateInstance create1,
	GDExtensionClassFreeInstance free_fn, bool exposed);

gd_sname *g_frame_method, *g_start_method;
std::string g_frames_name;

// obj.method(args...), a Variant answer; false when the call failed
bool ocall(GDExtensionObjectPtr obj, gd_sname *method, std::initializer_list<GDExtensionConstVariantPtr> args, var &out)
{
	var self;
	from_object(self.ptr(), &obj);
	self.made = true;
	GDExtensionCallError err{};
	variant_call(self.ptr(), method, args.begin(), GDExtensionInt(args.size()), out.ptr(), &err);
	out.made = true;
	return err.error == GDEXTENSION_CALL_OK;
}

// The block named, the class made, the hook asked for: nothing when VPMU_FAST_FRAMES is not set. The engine adds its
// servers to its singletons only after the extensions start, so RenderingServer's signal is joined in the first loop.
void start_pictures()
{
	const char *name = std::getenv("VPMU_FAST_FRAMES");
	if (!name || !*name) return;
	if (!global_singleton || !from_object || !from_sname || !from_callable || !callable_ctor || !callable_dtor || !object_destroy) {
		logf("the picture: the engine lacks a call it needs");
		return;
	}
	if (!g_frames.open(name)) { logf("the picture: no block \"%s\"", name); return; }
	g_frames_name = name;
	if (const char *hz = std::getenv("VPMU_FAST_FRAMES_HZ")) { const double v = std::atof(hz); if (v > 0) g_frame_every_ms = 1000.0 / v - 0.5; }
	g_engine_singleton = global_singleton(sname("Engine"));
	g_frames_class = sname("VPMUFastFrames");
	register_class(g_frames_class, sname("Object"), frames_create, frames_create1, frames_free, false);
	g_frame_method = sname("_vpmu_frame");
	g_start_method = sname("_vpmu_start");
	const std::vector<gd_sname *> methods = { g_frame_method, g_start_method };
	for (size_t i = 0; i < methods.size(); i++) {
		GDExtensionClassMethodInfo mi{};
		mi.name = methods[i];
		mi.method_userdata = reinterpret_cast<void *>(intptr_t(i));
		mi.call_func = frames_call;
		mi.ptrcall_func = ptrcall_unused;
		mi.method_flags = GDEXTENSION_METHOD_FLAG_NORMAL | GDEXTENSION_METHOD_FLAG_VARARG;
		classdb_register_method(g_library, g_frames_class, &mi);
	}
	g_frames_hook = classdb_construct_object(g_frames_class);   // freed at the end
	if (!g_frames_hook || !g_engine_singleton) { logf("the picture: no %s", g_frames_hook ? "Engine" : "object of its own"); return; }
	static gd_sname *call_deferred = sname("call_deferred");
	var method, result;
	from_sname(method.ptr(), g_start_method);
	method.made = true;
	if (!ocall(g_frames_hook, call_deferred, { method.ptr() }, result)) logf("the picture: the start was not deferred");
}

// in the engine's first loop: RenderingServer's frame_post_draw calls _vpmu_frame
void hook_frames()
{
	GDExtensionObjectPtr rs = global_singleton(sname("RenderingServer"));
	if (!rs) { logf("the picture: no RenderingServer"); return; }
	gd_callable callable;
	GDExtensionObjectPtr hook = g_frames_hook;
	const GDExtensionConstTypePtr cargs[2] = { &hook, g_frame_method };
	callable_ctor(&callable, cargs);
	var signal, cv, result;
	from_sname(signal.ptr(), sname("frame_post_draw"));
	signal.made = true;
	from_callable(cv.ptr(), &callable);
	cv.made = true;
	callable_dtor(&callable);
	static gd_sname *connect = sname("connect");
	const bool called = ocall(rs, connect, { signal.ptr(), cv.ptr() }, result);
	const int64_t code = called ? arg_int(result.ptr()) : -1;
	g_stats_from_ms = uint64_t(clock_ms());
	logf("the picture: block \"%s\" (%u bytes a slot), after each frame%s: %s", g_frames_name.c_str(), g_frames.header()->slot_bytes,
		g_frame_every_ms > 0 ? " (paced)" : "", code == 0 ? "hooked" : "NOT hooked");
}

// ---------------------------------------------------------------------------------------------------- data_received
// With VPMU_GD_PORTS, what comes in on a port the game monitors goes to it as that port's data_received, once a frame,
// on the engine's main thread (as the makers' serial module hands it over, deferred to the main loop). The game starts
// monitoring before its scene tree is there (Looney Tunes: in an autoload's _init), so the pump first runs before each
// frame is drawn (RenderingServer's frame_pre_draw, there from the start), then on the tree's process_frame, which
// runs whether or not the window draws, once the tree is up.

GDExtensionTypeFromVariantConstructorFunc to_object;
gd_sname *g_pump_class, *g_pump_method, *g_data_received;
GDExtensionObjectPtr g_pump = nullptr, g_pump_rs = nullptr;
bool g_pump_on_tree = false, g_pump_pre_draw = false;
uint64_t g_deliveries = 0, g_delivered_bytes = 0;

GDExtensionObjectPtr pump_create(void *, GDExtensionBool)
{
	static gd_sname *object_name = sname("Object");
	GDExtensionObjectPtr obj = classdb_construct_object(object_name);
	static int instance;
	object_set_instance(obj, g_pump_class, &instance);
	return obj;
}
GDExtensionObjectPtr pump_create1(void *userdata) { return pump_create(userdata, 1); }
void pump_free(void *, GDExtensionClassInstancePtr) {}
void monitor_pump();
void pump_call(void *, GDExtensionClassInstancePtr, const GDExtensionConstVariantPtr *, GDExtensionInt, GDExtensionVariantPtr,
	GDExtensionCallError *error)
{
	error->error = GDEXTENSION_CALL_OK;
	monitor_pump();
}

// target's signal joined to (or parted from) the pump's _vpmu_pump; true when joined
bool join_pump(GDExtensionObjectPtr target, gd_sname *signal_name, bool join)
{
	gd_callable callable;
	GDExtensionObjectPtr hook = g_pump;
	const GDExtensionConstTypePtr cargs[2] = { &hook, g_pump_method };
	callable_ctor(&callable, cargs);
	var signal, cv, result;
	from_sname(signal.ptr(), signal_name);
	signal.made = true;
	from_callable(cv.ptr(), &callable);
	cv.made = true;
	callable_dtor(&callable);
	static gd_sname *connect = sname("connect"), *disconnect = sname("disconnect");
	const bool called = ocall(target, join ? connect : disconnect, { signal.ptr(), cv.ptr() }, result);
	return called && (!join || arg_int(result.ptr()) == 0);
}

// the pump run again at the engine's next turn through its deferred calls, while the tree is not there (a window that
// draws no frame - a headless engine - runs no frame_pre_draw); at most so many times
int g_pump_deferrals = 0;
void defer_pump()
{
	if (g_pump_on_tree || !g_pump || ++g_pump_deferrals > 100000) return;
	static gd_sname *call_deferred = sname("call_deferred");
	var method, result;
	from_sname(method.ptr(), g_pump_method);
	method.made = true;
	ocall(g_pump, call_deferred, { method.ptr() }, result);
}

// the first port monitored: the pump made, and run before each frame is drawn until the tree is there
void start_pump()
{
	if (g_pump || !g_pump_class) return;
	g_pump = classdb_construct_object(g_pump_class);   // the library's, freed at the end
	g_pump_rs = global_singleton(sname("RenderingServer"));
	static gd_sname *pre_draw = sname("frame_pre_draw");
	const bool joined = g_pump_pre_draw = g_pump && g_pump_rs && join_pump(g_pump_rs, pre_draw, true);
	logf("data_received: %s", joined ? "each frame, before it is drawn, until the scene tree is up" : "not before the scene tree is up");
	defer_pump();
}

void monitor(serial *p, bool on)
{
	bool first;
	{
		std::lock_guard<std::mutex> lk(g_monitor_mutex);
		const auto it = std::find(g_monitored.begin(), g_monitored.end(), p);
		if (on && it == g_monitored.end()) g_monitored.push_back(p);
		if (!on && it != g_monitored.end()) g_monitored.erase(it);
		first = on && !g_pump;
	}
	if (first) start_pump();
}

void monitor_pump()
{
	if (!g_pump_on_tree) {
		static gd_sname *engine_name = sname("Engine"), *get_main_loop = sname("get_main_loop"), *process_frame = sname("process_frame"),
			*pre_draw = sname("frame_pre_draw");
		GDExtensionObjectPtr engine_obj = global_singleton(engine_name);
		var engine, loop;
		from_object(engine.ptr(), &engine_obj);
		engine.made = true;
		GDExtensionObjectPtr tree = nullptr;
		if (engine_obj && vcall(engine, get_main_loop, loop) && variant_get_type(loop.ptr()) == GDEXTENSION_VARIANT_TYPE_OBJECT)
			to_object(&tree, loop.ptr());
		if (tree && join_pump(tree, process_frame, true)) {
			if (g_pump_pre_draw) join_pump(g_pump_rs, pre_draw, false);
			g_pump_on_tree = true;
			logf("data_received: each frame, from the scene tree's process_frame (after %d deferred turns)", g_pump_deferrals);
		} else defer_pump();
	}
	// what each monitored port has, taken under the lock; each port's object held (a reference) until its signal is out
	struct delivery { var obj; std::string bytes; };
	std::vector<std::unique_ptr<delivery>> out;
	{
		std::lock_guard<std::mutex> lk(g_monitor_mutex);
		for (serial *p : g_monitored) {
			std::lock_guard<std::mutex> plk(p->m);
			p->pump_locked();
			if (p->in.empty() || !p->self) continue;
			auto d = std::make_unique<delivery>();
			from_object(d->obj.ptr(), &p->self);
			d->obj.made = true;
			d->bytes.swap(p->in);
			out.push_back(std::move(d));
		}
	}
	static gd_sname *emit = sname("emit_signal");
	for (const auto &d : out) {
		if (variant_get_type(d->obj.ptr()) != GDEXTENSION_VARIANT_TYPE_OBJECT) continue;   // the port is going
		var name, bytes, result;
		from_sname(name.ptr(), g_data_received);
		name.made = true;
		ret_bytes(bytes.ptr(), d->bytes);
		bytes.made = true;
		const GDExtensionConstVariantPtr a[2] = { name.ptr(), bytes.ptr() };
		GDExtensionCallError err{};
		variant_call(d->obj.ptr(), emit, a, 2, result.ptr(), &err);
		result.made = true;
		g_deliveries++;
		g_delivered_bytes += d->bytes.size();
	}
}

// the class's typed methods, properties and signal, as the Spooky game's scripts call them (VPMU_GD_PORTS)
void register_typed()
{
	gd_sname *empty = sname("");
	gd_string *no_hint = new gd_string;   // kept: the engine copies it, the library's for its life either way
	make_string(*no_hint, "");
	auto info = [&](GDExtensionVariantType type, const char *name) {
		GDExtensionPropertyInfo i{};
		i.type = type;
		i.name = name ? sname(name) : empty;
		i.class_name = empty;
		i.hint_string = no_hint;
		i.usage = 6;   // PROPERTY_USAGE_DEFAULT
		return i;
	};
	for (const method_def &m : kMethods) {
		GDExtensionPropertyInfo ret = info(m.ret, nullptr), arg = info(m.arg, m.arg_name);
		GDExtensionClassMethodArgumentMetadata meta = GDEXTENSION_METHOD_ARGUMENT_METADATA_NONE;
		gd_variant def;
		GDExtensionVariantPtr defs[1] = { &def };
		if (m.default_type == T_STRING) ret_string(&def, "", false);
		else if (m.default_type == T_INT) ret_int(&def, m.default_int);
		GDExtensionClassMethodInfo mi{};
		mi.name = sname(m.name);
		mi.method_userdata = reinterpret_cast<void *>(intptr_t(m.id));
		mi.call_func = call;
		mi.ptrcall_func = ptrcall;
		mi.method_flags = GDEXTENSION_METHOD_FLAG_NORMAL | (m.is_static ? GDEXTENSION_METHOD_FLAG_STATIC : 0);
		mi.has_return_value = m.ret != T_NIL;
		mi.return_value_info = mi.has_return_value ? &ret : nullptr;
		mi.return_value_metadata = GDEXTENSION_METHOD_ARGUMENT_METADATA_NONE;
		mi.argument_count = m.arg != T_NIL ? 1 : 0;
		mi.arguments_info = mi.argument_count ? &arg : nullptr;
		mi.arguments_metadata = mi.argument_count ? &meta : nullptr;
		mi.default_argument_count = m.default_type != T_NIL ? 1 : 0;
		mi.default_arguments = mi.default_argument_count ? defs : nullptr;
		classdb_register_method(g_library, g_class_name, &mi);
		if (m.default_type != T_NIL) variant_destroy(&def);
	}
	if (classdb_register_property)
		for (const property_def &p : kProperties) {
			const GDExtensionPropertyInfo i = info(p.type, p.name);
			classdb_register_property(g_library, g_class_name, &i, sname(p.setter), sname(p.getter));
		}
	g_data_received = sname("data_received");
	if (classdb_register_signal) {
		const GDExtensionPropertyInfo data = info(T_BYTES, "data");
		classdb_register_signal(g_library, g_class_name, g_data_received, &data, 1);
	}
	// the pump's class: one method, which the frame's signal calls
	g_pump_class = sname("VPMUSerialPump");
	register_class(g_pump_class, sname("Object"), pump_create, pump_create1, pump_free, false);
	g_pump_method = sname("_vpmu_pump");
	GDExtensionClassMethodInfo mi{};
	mi.name = g_pump_method;
	mi.call_func = pump_call;
	mi.ptrcall_func = ptrcall_unused;
	mi.method_flags = GDEXTENSION_METHOD_FLAG_NORMAL | GDEXTENSION_METHOD_FLAG_VARARG;
	classdb_register_method(g_library, g_pump_class, &mi);
}

// ---------------------------------------------------------------------------------------------------- setup

// a class of this library's, through 4.4's call or 4.1's (an unexposed one is hidden from the game only on 4.4 on)
void register_class(gd_sname *name, gd_sname *parent, GDExtensionClassCreateInstance2 create, GDExtensionClassCreateInstance create1,
	GDExtensionClassFreeInstance free_fn, bool exposed)
{
	if (classdb_register_class4) {
		GDExtensionClassCreationInfo4 info{};
		info.is_exposed = exposed ? 1 : 0;
		info.create_instance_func = create;
		info.free_instance_func = free_fn;
		classdb_register_class4(g_library, name, parent, &info);
	} else {   // 4.1 to 4.3
		GDExtensionClassCreationInfo info{};
		info.create_instance_func = create1;
		info.free_instance_func = free_fn;
		classdb_register_class1(g_library, name, parent, &info);
	}
}

template <typename T> void get(T &fn, const char *name) { fn = reinterpret_cast<T>(gp(name)); if (!fn) logf("the engine has no %s", name); }
// the engine's version: a call is asked for only where it is (Godot logs an error for one it does not have)
GDExtensionGodotVersion g_version{};
bool since(uint32_t minor) { return g_version.major > 4 || (g_version.major == 4 && g_version.minor >= minor); }

void initialize(void *, GDExtensionInitializationLevel level)
{
	if (level != GDEXTENSION_INITIALIZATION_SCENE) return;
#ifdef _WIN32
	WSADATA wsa;
	WSAStartup(MAKEWORD(2, 2), &wsa);
	logf("Linux commands %s", guard_processes() ? "answered here (none runs)" : "NOT guarded: the engine imports no CreateProcessW");
	logf("scripts that are not in the game's folder are looked for %s", remember_absent_scripts() ? "once" : "each time: the engine opens files another way");
#endif

	g_class_name = sname("SerialPort");
	g_parent_name = sname("RefCounted");
	register_class(g_class_name, g_parent_name, create_instance, create_instance1, free_instance, true);

	if (ports_named()) register_typed();
	else for (const method_def &m : kMethods) {
		GDExtensionPropertyInfo ret{};
		gd_sname *empty = sname("");
		gd_string hint;
		make_string(hint, "");
		ret.type = m.ret;
		ret.name = empty;
		ret.class_name = empty;
		ret.hint_string = new gd_string(hint);
		ret.usage = 6;   // PROPERTY_USAGE_DEFAULT
		GDExtensionClassMethodInfo mi{};
		mi.name = sname(m.name);
		mi.method_userdata = reinterpret_cast<void *>(intptr_t(m.id));
		mi.call_func = call;
		mi.ptrcall_func = ptrcall_unused;   // never used: vararg methods are called with Variants
		mi.method_flags = GDEXTENSION_METHOD_FLAG_NORMAL | GDEXTENSION_METHOD_FLAG_VARARG | (m.is_static ? GDEXTENSION_METHOD_FLAG_STATIC : 0);
		mi.has_return_value = m.ret != GDEXTENSION_VARIANT_TYPE_NIL;
		mi.return_value_info = mi.has_return_value ? &ret : nullptr;
		mi.return_value_metadata = GDEXTENSION_METHOD_ARGUMENT_METADATA_NONE;
		classdb_register_method(g_library, g_class_name, &mi);
	}
	const struct { const char *name; int v; } kFlow[] = { { "FLOWCONTROL_NONE", 0 }, { "FLOWCONTROL_SOFTWARE", 1 }, { "FLOWCONTROL_HARDWARE", 2 } };
	gd_sname *flow_enum = sname("FlowControl");
	for (const auto &c : kFlow) classdb_register_constant(g_library, g_class_name, flow_enum, sname(c.name), c.v, 0);
	std::string named;
	for (const port_link &l : port_links()) named += (named.empty() ? "" : ", ") + l.port + (l.bps > 0 ? " (paced)" : "");
	logf("SerialPort registered (%d %s methods, through Godot %s's calls): ports %s", int(sizeof(kMethods) / sizeof(kMethods[0])),
		ports_named() ? "typed" : "vararg", classdb_register_class4 ? "4.4" : "4.1", named.empty() ? "(none)" : named.c_str());
	start_pictures();
}

void deinitialize(void *, GDExtensionInitializationLevel level)
{
	if (level != GDEXTENSION_INITIALIZATION_SCENE) return;
	if (g_frames_hook && object_destroy) object_destroy(g_frames_hook);   // its connection goes with it
	g_frames_hook = nullptr;
	if (g_pump && object_destroy) object_destroy(g_pump);
	g_pump = nullptr;
	if (g_pictures) logf("the picture: %llu in all", (unsigned long long)g_pictures);
	if (g_deliveries) logf("data_received: %llu times, %llu bytes", (unsigned long long)g_deliveries, (unsigned long long)g_delivered_bytes);
#ifdef _WIN32
	if (g_absent_answers) logf("scripts not there: %llu looks answered here", (unsigned long long)g_absent_answers.load());
	logf("done: %llu of the game's commands not run", (unsigned long long)g_commands.load());
#else
	logf("done");
#endif
}

} // namespace

extern "C" VPMU_GD_EXPORT GDExtensionBool vpmu_fast_gd_init(GDExtensionInterfaceGetProcAddress get_proc_address,
	GDExtensionClassLibraryPtr library, GDExtensionInitialization *init)
{
	gp = get_proc_address;
	g_library = library;
	if (const char *path = std::getenv("VPMU_FAST_GD_LOG")) g_log = std::fopen(path, "a");
	GDExtensionInterfaceGetGodotVersion godot_version = nullptr;
	get(godot_version, "get_godot_version");   // 4.1 on (4.5 adds a second form; this one stays)
	if (godot_version) godot_version(&g_version);
	logf("Godot %s", g_version.string ? g_version.string : "(version unknown)");
#ifdef _WIN32
	park_window();   // now: the engine makes its window before the extension's classes
	// what the engine plays, into PinMAME's sound: its audio driver starts after this
	if (const char *ring = std::getenv("VPMU_FAST_SOUND")) vpmu_sound_out::into_ring(GetModuleHandleW(nullptr), ring, &logf);
#endif
	if (since(4)) get(classdb_register_class4, "classdb_register_extension_class4");
	else get(classdb_register_class1, "classdb_register_extension_class");
	get(classdb_register_method, "classdb_register_extension_class_method");
	get(classdb_register_constant, "classdb_register_extension_class_integer_constant");
	get(classdb_register_property, "classdb_register_extension_class_property");
	get(classdb_register_signal, "classdb_register_extension_class_signal");
	get(classdb_unregister_class, "classdb_unregister_extension_class");
	get(classdb_construct_object, since(4) ? "classdb_construct_object2" : "classdb_construct_object");
	get(object_set_instance, "object_set_instance");
	get(object_destroy, "object_destroy");
	if (since(4)) get(callable_custom_create2, "callable_custom_create2");
	if (since(2)) get(string_name_new, "string_name_new_with_latin1_chars");
	else get(string_new_latin1_z, "string_new_with_latin1_chars");
	get(string_new_utf8, "string_new_with_utf8_chars_and_len");
	get(string_new_latin1, "string_new_with_latin1_chars_and_len");
	get(string_to_utf8, "string_to_utf8_chars");
	get(variant_ptr_constructor, "variant_get_ptr_constructor");
	get(variant_ptr_destructor, "variant_get_ptr_destructor");
	get(variant_from_type_ctor, "get_variant_from_type_constructor");
	get(variant_to_type_ctor, "get_variant_to_type_constructor");
	get(variant_get_type, "variant_get_type");
	get(variant_new_copy, "variant_new_copy");
	get(variant_destroy, "variant_destroy");
	get(variant_call, "variant_call");
	get(dictionary_index, "dictionary_operator_index");
	get(global_singleton, "global_get_singleton");
	get(pba_index_const, "packed_byte_array_operator_index_const");
	get(pba_index, "packed_byte_array_operator_index");
	if ((!classdb_register_class4 && !classdb_register_class1) || !classdb_register_method || !classdb_construct_object
		|| !variant_from_type_ctor || !variant_to_type_ctor || (!string_name_new && !string_new_latin1_z)) return 0;
	from_bool = variant_from_type_ctor(GDEXTENSION_VARIANT_TYPE_BOOL);
	from_int = variant_from_type_ctor(GDEXTENSION_VARIANT_TYPE_INT);
	from_string = variant_from_type_ctor(GDEXTENSION_VARIANT_TYPE_STRING);
	from_dict = variant_from_type_ctor(GDEXTENSION_VARIANT_TYPE_DICTIONARY);
	from_pba = variant_from_type_ctor(GDEXTENSION_VARIANT_TYPE_PACKED_BYTE_ARRAY);
	to_dict = variant_to_type_ctor(GDEXTENSION_VARIANT_TYPE_DICTIONARY);
	to_object = variant_to_type_ctor(GDEXTENSION_VARIANT_TYPE_OBJECT);
	to_bool = variant_to_type_ctor(GDEXTENSION_VARIANT_TYPE_BOOL);
	to_int = variant_to_type_ctor(GDEXTENSION_VARIANT_TYPE_INT);
	to_string = variant_to_type_ctor(GDEXTENSION_VARIANT_TYPE_STRING);
	to_pba = variant_to_type_ctor(GDEXTENSION_VARIANT_TYPE_PACKED_BYTE_ARRAY);
	string_dtor = variant_ptr_destructor(GDEXTENSION_VARIANT_TYPE_STRING);
	sname_dtor = variant_ptr_destructor(GDEXTENSION_VARIANT_TYPE_STRING_NAME);
	dict_dtor = variant_ptr_destructor(GDEXTENSION_VARIANT_TYPE_DICTIONARY);
	pba_dtor = variant_ptr_destructor(GDEXTENSION_VARIANT_TYPE_PACKED_BYTE_ARRAY);
	pba_ctor = variant_ptr_constructor(GDEXTENSION_VARIANT_TYPE_PACKED_BYTE_ARRAY, 0);
	dict_ctor = variant_ptr_constructor(GDEXTENSION_VARIANT_TYPE_DICTIONARY, 0);
	sname_from_string = variant_ptr_constructor(GDEXTENSION_VARIANT_TYPE_STRING_NAME, 2);   // StringName(String)
	from_object = variant_from_type_ctor(GDEXTENSION_VARIANT_TYPE_OBJECT);
	from_sname = variant_from_type_ctor(GDEXTENSION_VARIANT_TYPE_STRING_NAME);
	from_callable = variant_from_type_ctor(GDEXTENSION_VARIANT_TYPE_CALLABLE);
	callable_ctor = variant_ptr_constructor(GDEXTENSION_VARIANT_TYPE_CALLABLE, 2);
	callable_dtor = variant_ptr_destructor(GDEXTENSION_VARIANT_TYPE_CALLABLE);
	if (!string_name_new && !sname_from_string) return 0;
	init->initialize = initialize;
	init->deinitialize = deinitialize;
	init->userdata = nullptr;
	init->minimum_initialization_level = GDEXTENSION_INITIALIZATION_SCENE;
	logf("vpmu_fast_gd loaded");
	return 1;
}
