// license:BSD-3-Clause

// VPMU's ELF host - libftdi1, the USB chip's library the game's program reaches its board through: the same device
// as ftdi_vpmu.cpp (off Windows) and ftd2xx_vpmu.cpp, over Winsock. VPMU_PROC_LINK=tcp:127.0.0.1:<port>#<token>
// in the environment: opening the device connects to VPMU and sends the token as the first line; after that the
// link carries the board's bytes as they are, both ways. Without it there is no device, as with no board plugged
// in. The program's ftdi_context is its own (libftdi's layout): the host keeps its device beside it, by address.
// VPMU_PROC_LINK_PACE_US (default 1000): a write starts at least that long after the last one started.
// VPMU_ELF_FTDI_TRACE=1: every call of the program's, its thread, sizes and result.

#include "elf_host.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <algorithm>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace elf_host {

namespace {

const int k_vendor = 0x0403, k_product = 0x6001;

struct link_address { std::string host, port, token; };

bool parse_link(link_address &a)
{
	const char *v = getenv("VPMU_PROC_LINK");
	if (!v || strncmp(v, "tcp:", 4) != 0) return false;
	std::string s(v + 4);
	const size_t hash = s.find('#'), colon = s.rfind(':', hash);
	if (hash == std::string::npos || colon == std::string::npos) return false;
	a.host = s.substr(0, colon);
	a.port = s.substr(colon + 1, hash - colon - 1);
	a.token = s.substr(hash + 1);
	return !a.host.empty() && !a.port.empty();
}

bool tracing()
{
	static const bool on = getenv("VPMU_ELF_FTDI_TRACE") && !strcmp(getenv("VPMU_ELF_FTDI_TRACE"), "1");
	return on;
}
#define TRACE(...) do { if (tracing()) log(__VA_ARGS__); } while (0)

thread_local std::string t_error;
int fail_ftdi(int code, const char *why) { t_error = why; return code; }

struct device {
	SOCKET s = INVALID_SOCKET;
	std::mutex mu;
	std::vector<uint8_t> rx;
	uint64_t in = 0, out = 0, paced = 0;
	int64_t pace_ns = 0, last_write = 0;
};

std::mutex g_lock;
std::map<const void *, device *> g_devices;

device *as_device(const void *c)
{
	std::lock_guard<std::mutex> l(g_lock);
	auto it = g_devices.find(c);
	return it == g_devices.end() ? nullptr : it->second;
}

void pace_wait(device *d)
{
	if (!d->pace_ns) return;
	const int64_t due = d->last_write + d->pace_ns;
	int64_t now = int64_t(now_ns_monotonic());
	if (d->last_write && now < due) {
		d->paced++;
		while ((now = int64_t(now_ns_monotonic())) < due) {
			if (due - now > 1500000) Sleep(1);
			else YieldProcessor();
		}
	}
	d->last_write = now;
}

bool pull(device *d)
{
	for (;;) {
		u_long n = 0;
		if (ioctlsocket(d->s, FIONREAD, &n) != 0) return false;
		if (n == 0) {
			WSAPOLLFD p = { d->s, POLLRDNORM, 0 };
			if (WSAPoll(&p, 1, 0) > 0) {
				if (p.revents & (POLLHUP | POLLERR)) return false;
				char c;
				if (recv(d->s, &c, 1, MSG_PEEK) <= 0) return false;
				continue;
			}
			return true;
		}
		const size_t at = d->rx.size();
		d->rx.resize(at + n);
		const int got = recv(d->s, reinterpret_cast<char *>(d->rx.data() + at), int(n), 0);
		if (got <= 0) { d->rx.resize(at); return false; }
		d->rx.resize(at + size_t(got));
		d->in += uint64_t(got);
	}
}

struct device_list { device_list *next; void *dev; };

int f_init(void *c) { TRACE("[ftdi] t%lu init %p", GetCurrentThreadId(), c); return 0; }
int f_usb_close(void *ctx);
void f_deinit(void *ctx) { TRACE("[ftdi] t%lu deinit %p", GetCurrentThreadId(), ctx); if (as_device(ctx)) f_usb_close(ctx); }
int f_usb_find_all(void *, device_list **list, int vendor, int product)
{
	if (!list) return fail_ftdi(-1, "no list");
	*list = nullptr;
	link_address a;
	if (vendor != k_vendor || product != k_product || !parse_link(a)) { log("[elf] libftdi: no board (no link to VPMU)"); return 0; }
	*list = static_cast<device_list *>(libc_malloc(sizeof(device_list)));
	(*list)->next = nullptr;
	(*list)->dev = nullptr;
	return 1;
}
void f_list_free(device_list **list)
{
	if (!list) return;
	for (device_list *d = *list; d;) { device_list *n = d->next; libc_free(d); d = n; }
	*list = nullptr;
}
int f_usb_get_strings(void *, void *, char *m, int ml, char *d, int dl, char *s, int sl)
{
	if (m && ml > 0) snprintf(m, size_t(ml), "%s", "VPMU");
	if (d && dl > 0) snprintf(d, size_t(dl), "%s", "VPMU P-ROC");
	if (s && sl > 0) snprintf(s, size_t(sl), "%s", "VPMU0001");
	return 0;
}
int f_usb_open(void *ctx, int vendor, int product)
{
	TRACE("[ftdi] t%lu open %p", GetCurrentThreadId(), ctx);
	trace_this_thread(true);
	link_address a;
	if (vendor != k_vendor || product != k_product || !parse_link(a)) return fail_ftdi(-3, "device not found");
	addrinfo hints = {}, *res = nullptr;
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_STREAM;
	if (getaddrinfo(a.host.c_str(), a.port.c_str(), &hints, &res) != 0 || !res) return fail_ftdi(-3, "device not found");
	const SOCKET s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
	const bool up = s != INVALID_SOCKET && connect(s, res->ai_addr, int(res->ai_addrlen)) == 0;
	freeaddrinfo(res);
	if (!up) {
		if (s != INVALID_SOCKET) closesocket(s);
		log("[elf] libftdi: VPMU does not answer on %s:%s", a.host.c_str(), a.port.c_str());
		return fail_ftdi(-8, "VPMU does not answer");
	}
	BOOL one = TRUE;
	setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&one), sizeof one);
	const std::string hello = a.token + "\n";
	if (send(s, hello.c_str(), int(hello.size()), 0) != int(hello.size())) { closesocket(s); return fail_ftdi(-8, "the link closed"); }
	device *d = new device;
	d->s = s;
	long us = 1000;
	if (const char *v = getenv("VPMU_PROC_LINK_PACE_US")) us = strtol(v, nullptr, 10);
	if (us > 0) d->pace_ns = int64_t(us) * 1000;
	{
		std::lock_guard<std::mutex> l(g_lock);
		g_devices[ctx] = d;
	}
	log("[elf] libftdi: linked to VPMU on %s:%s", a.host.c_str(), a.port.c_str());
	return 0;
}
int f_usb_close(void *ctx)
{
	TRACE("[ftdi] t%lu close %p", GetCurrentThreadId(), ctx);
	device *d;
	{
		std::lock_guard<std::mutex> l(g_lock);
		auto it = g_devices.find(ctx);
		if (it == g_devices.end()) return 0;
		d = it->second;
		g_devices.erase(it);
	}
	log("[elf] libftdi: closed, %llu bytes in, %llu out, %llu writes paced", (unsigned long long)d->in,
		(unsigned long long)d->out, (unsigned long long)d->paced);
	closesocket(d->s);
	delete d;
	return 0;
}
int f_read_chipid(void *ctx, unsigned *chipid)
{
	if (!as_device(ctx) || !chipid) return fail_ftdi(-1, "device not open");
	*chipid = 0x56504d55;
	return 0;
}
int f_ok_if_open(void *ctx, unsigned v)
{
	TRACE("[ftdi] t%lu set %u on %p", GetCurrentThreadId(), v, ctx);
	return as_device(ctx) ? 0 : fail_ftdi(-1, "device not open");
}
int f_read_data(void *ctx, uint8_t *buf, int size)
{
	device *d = as_device(ctx);
	if (!d || !buf || size < 0) return fail_ftdi(-666, "device not open");
	std::lock_guard<std::mutex> lk(d->mu);
	bool alive = pull(d);
	if (alive && d->rx.empty() && size) {
		WSAPOLLFD p = { d->s, POLLRDNORM, 0 };
		if (WSAPoll(&p, 1, 2) > 0) alive = pull(d);
	}
	const size_t n = std::min(d->rx.size(), size_t(size));
	memcpy(buf, d->rx.data(), n);
	d->rx.erase(d->rx.begin(), d->rx.begin() + std::ptrdiff_t(n));
	if (tracing() && (n || !alive)) log("[ftdi] t%lu read %d: %zu%s", GetCurrentThreadId(), size, n, alive ? "" : " (closed)");
	if (!alive && !n) return fail_ftdi(-1, "the link closed");
	return int(n);
}
int f_write_data(void *ctx, const uint8_t *buf, int size)
{
	device *d = as_device(ctx);
	if (!d || !buf || size < 0) return fail_ftdi(-666, "device not open");
	pace_wait(d);
	int done = 0;
	while (done < size) {
		const int n = send(d->s, reinterpret_cast<const char *>(buf + done), size - done, 0);
		if (n <= 0) break;
		done += n;
	}
	{
		std::lock_guard<std::mutex> lk(d->mu);
		d->out += uint64_t(done);
	}
	TRACE("[ftdi] t%lu write %d: %d", GetCurrentThreadId(), size, done);
	if (done != size) return done ? done : fail_ftdi(-1, "the link closed");
	return done;
}
const char *f_get_error_string(void *) { TRACE("[ftdi] t%lu error string: %s", GetCurrentThreadId(), t_error.c_str()); return t_error.c_str(); }

} // namespace

void register_ftdi()
{
#define S(n, f, sig) { n, reinterpret_cast<void *>(&f), sig }
	static const fn_entry fns[] = {
		S("ftdi_init", f_init, "i:p"),
		S("ftdi_deinit", f_deinit, "v:p"),
		S("ftdi_usb_find_all", f_usb_find_all, "i:ppii"),
		S("ftdi_list_free", f_list_free, "v:p"),
		S("ftdi_usb_get_strings", f_usb_get_strings, "i:pppipipi"),
		S("ftdi_usb_open", f_usb_open, "i:pii"),
		S("ftdi_usb_close", f_usb_close, "i:p"),
		S("ftdi_read_chipid", f_read_chipid, "i:pp"),
		S("ftdi_read_data_set_chunksize", f_ok_if_open, "i:pi"),
		S("ftdi_set_latency_timer", f_ok_if_open, "i:pi"),
		S("ftdi_read_data", f_read_data, "i:ppi"),
		S("ftdi_write_data", f_write_data, "i:ppi"),
		S("ftdi_get_error_string", f_get_error_string, "p:p"),
	};
#undef S
	provide("libftdi1.so.2", fns, sizeof fns / sizeof fns[0]);
}

} // namespace elf_host
