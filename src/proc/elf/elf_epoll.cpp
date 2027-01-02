// license:BSD-3-Clause

// VPMU's ELF host - epoll, eventfd and timerfd, for a program that waits for its network with them (asio's reactor).
// An eventfd is readable through a socket of its own, connected to itself, so that one WSAPoll waits for sockets,
// eventfds and a change of what is waited for; a timerfd is the wait's limit.
// A descriptor waited for edge-triggered (EPOLLET) is reported once, and again only after the program read from it (or,
// for room to write, after it was full): what Linux reports a second time in between, the program would find by reading.
// Registered for the programs that need it only (register_av): others do without, as their libraries know how to.

#include "elf_host.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <map>
#include <mutex>
#include <vector>

namespace elf_host {

namespace {

constexpr uint32_t k_in = 1, k_out = 4, k_err = 8, k_hup = 0x10, k_et = 0x80000000u, k_oneshot = 0x40000000u;
constexpr int k_nonblock = 0x800;

// a UDP socket of the loopback connected to itself: readable from a tell() to the next clear()
class bell {
public:
	bell()
	{
		sockaddr_in in {};
		in.sin_family = AF_INET;
		in.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		int len = sizeof in;
		m_s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
		u_long nb = 1;
		if (m_s == INVALID_SOCKET || bind(m_s, reinterpret_cast<sockaddr *>(&in), sizeof in) || getsockname(m_s, reinterpret_cast<sockaddr *>(&in), &len)
			|| connect(m_s, reinterpret_cast<sockaddr *>(&in), sizeof in) || ioctlsocket(m_s, FIONBIO, &nb))
			fatal("[elf] no socket to wake a wait with: %d", WSAGetLastError());
	}
	~bell() { closesocket(m_s); }
	bell(const bell &) = delete;
	bell &operator=(const bell &) = delete;
	void tell() { send(m_s, "", 1, 0); }
	void clear() { char b[16]; while (recv(m_s, b, sizeof b, 0) > 0) {} }
	SOCKET s() const { return m_s; }
private:
	SOCKET m_s = INVALID_SOCKET;
};

struct event_fd : fd_device {
	event_fd() : fd_device(what::event) {}
	std::mutex mu;
	uint64_t count = 0;
	bool semaphore = false, blocks = false;
	bell b;
	int64_t read(void *buf, size_t n) override
	{
		if (n < 8) return fail(L_EINVAL);
		for (;;) {
			{
				std::lock_guard<std::mutex> l(mu);
				if (count) {
					const uint64_t v = semaphore ? 1 : count;
					count -= v;
					if (!count) b.clear();
					memcpy(buf, &v, 8);
					return 8;
				}
			}
			if (!blocks) return fail(L_EAGAIN);
			WSAPOLLFD p = { b.s(), POLLRDNORM, 0 };
			WSAPoll(&p, 1, int(k_cancel_look_ms));
			cancel_point();
		}
	}
	int64_t write(const void *buf, size_t n) override
	{
		if (n < 8) return fail(L_EINVAL);
		uint64_t v;
		memcpy(&v, buf, 8);
		std::lock_guard<std::mutex> l(mu);
		if (!count && v) b.tell();
		count += v;
		return 8;
	}
};

struct timer_fd : fd_device {
	timer_fd() : fd_device(what::timer) {}
	std::mutex mu;
	int clock = 1;
	uint64_t due = 0, every = 0;   // ns (now_ns_monotonic's); due 0: off
	// the times it ran out since it was read or set last
	uint64_t ran_out(uint64_t now) const { return !due || now < due ? 0 : every ? 1 + (now - due) / every : 1; }
	int64_t read(void *buf, size_t n) override
	{
		if (n < 8) return fail(L_EINVAL);
		std::lock_guard<std::mutex> l(mu);
		const uint64_t v = ran_out(now_ns_monotonic());
		if (!v) return fail(L_EAGAIN);
		due = every ? due + v * every : 0;
		memcpy(buf, &v, 8);
		return 8;
	}
	int64_t write(const void *, size_t) override { return fail(L_EINVAL); }
};

#pragma pack(push, 1)
struct lepoll_event { uint32_t events; uint64_t data; };
#pragma pack(pop)
static_assert(sizeof(lepoll_event) == 12, "epoll_event is packed on x86-64");

struct watch { uint32_t events = 0; uint64_t data = 0; bool in_told = false, out_told = false, off = false; };

struct epoll_fd : fd_device {
	epoll_fd() : fd_device(what::epoll) {}
	std::mutex mu;
	std::map<int, watch> watched;
	std::atomic<int> waiting { 0 };
	bell changed;
	void change() { if (waiting) changed.tell(); }
	int64_t read(void *, size_t) override { return fail(L_EINVAL); }
	int64_t write(const void *, size_t) override { return fail(L_EINVAL); }
};
template<class T> std::shared_ptr<T> as(const std::shared_ptr<fd_device> &d, fd_device::what w) { return d && d->is == w ? std::static_pointer_cast<T>(d) : nullptr; }

std::mutex g_mu;
std::vector<std::weak_ptr<epoll_fd>> g_epolls;

void used(int fd, fd_use what)
{
	std::vector<std::shared_ptr<epoll_fd>> all;
	{
		std::lock_guard<std::mutex> l(g_mu);
		for (auto &w : g_epolls) if (auto e = w.lock()) all.push_back(std::move(e));
	}
	for (auto &e : all) {
		std::lock_guard<std::mutex> l(e->mu);
		auto it = e->watched.find(fd);
		if (it == e->watched.end()) continue;
		if (what == fd_use::close) { e->watched.erase(it); e->change(); continue; }
		bool &told = what == fd_use::read ? it->second.in_told : it->second.out_told;
		if (told) { told = false; e->change(); }
	}
}

int l_eventfd(uint32_t first, int flags)
{
	auto d = std::make_shared<event_fd>();
	d->semaphore = (flags & 1) != 0;
	d->blocks = !(flags & k_nonblock);
	if (first) { const uint64_t v = first; d->write(&v, 8); }
	return fd_of_device(d, 2 | (flags & k_nonblock));
}

struct lits { int64_t every_s, every_ns, in_s, in_ns; };
int l_timerfd_create(int clock, int flags)
{
	auto d = std::make_shared<timer_fd>();
	d->clock = clock;
	return fd_of_device(d, 2 | (flags & k_nonblock));
}
int l_timerfd_settime(int fd, int flags, const lits *t, lits *old)
{
	auto d = as<timer_fd>(fd_device_of(fd), fd_device::what::timer);
	if (!d) return fail(L_EINVAL);
	const uint64_t now = now_ns_monotonic();
	{
		std::lock_guard<std::mutex> l(d->mu);
		if (old) {
			const uint64_t left = d->due > now ? d->due - now : d->due ? 1 : 0;
			*old = { int64_t(d->every / 1000000000), int64_t(d->every % 1000000000), int64_t(left / 1000000000), int64_t(left % 1000000000) };
		}
		const uint64_t in = uint64_t(t->in_s) * 1000000000 + uint64_t(t->in_ns);
		d->every = uint64_t(t->every_s) * 1000000000 + uint64_t(t->every_ns);
		// (an absolute time is the monotonic clock's, or 1 ns: at once)
		d->due = !in ? 0 : (flags & 1) ? in : now + in;
	}
	std::lock_guard<std::mutex> l(g_mu);
	for (auto &w : g_epolls) if (auto e = w.lock()) e->change();
	return 0;
}

int epoll_make()
{
	auto d = std::make_shared<epoll_fd>();
	{
		std::lock_guard<std::mutex> l(g_mu);
		g_epolls.push_back(d);
	}
	return fd_of_device(d, 2);
}
int l_epoll_create(int n) { return n > 0 ? epoll_make() : fail(L_EINVAL); }
int l_epoll_create1(int) { return epoll_make(); }

int l_epoll_ctl(int ep, int op, int fd, const lepoll_event *ev)
{
	auto e = as<epoll_fd>(fd_device_of(ep), fd_device::what::epoll);
	if (!e) return fail(L_EINVAL);
	if (!fd_valid(fd)) return fail(L_EBADF);
	if (fd_socket(fd) == uintptr_t(INVALID_SOCKET)) {
		auto d = fd_device_of(fd);
		if (!d || d->is == fd_device::what::epoll) return fail(L_EPERM);
	}
	std::lock_guard<std::mutex> l(e->mu);
	auto it = e->watched.find(fd);
	if (op == 1) {            // EPOLL_CTL_ADD
		if (it != e->watched.end()) return fail(L_EEXIST);
		e->watched[fd] = { ev->events, ev->data };
	} else if (op == 2) {     // EPOLL_CTL_DEL
		if (it == e->watched.end()) return fail(L_ENOENT);
		e->watched.erase(it);
	} else if (op == 3) {     // EPOLL_CTL_MOD
		if (it == e->watched.end()) return fail(L_ENOENT);
		it->second = { ev->events, ev->data };
	} else return fail(L_EINVAL);
	e->change();
	return 0;
}

int l_epoll_wait(int ep, lepoll_event *out, int most, int timeout)
{
	auto e = as<epoll_fd>(fd_device_of(ep), fd_device::what::epoll);
	if (!e) return fail(L_EINVAL);
	if (most <= 0) return fail(L_EINVAL);
	const uint64_t start = now_ns_monotonic();
	std::vector<WSAPOLLFD> p;
	std::vector<int> fds;
	struct waits { epoll_fd *e; ~waits() { e->waiting--; } } counted { e.get() };
	e->waiting++;
	for (;;) {
		cancel_point();
		p.assign(1, { e->changed.s(), POLLRDNORM, 0 });
		fds.assign(1, -1);
		int n = 0;
		const uint64_t now = now_ns_monotonic();
		int64_t wait_ns = timeout < 0 ? int64_t(k_cancel_look_ms) * 1000000 : std::max<int64_t>(0, int64_t(timeout) * 1000000 - int64_t(now - start));
		const bool last = timeout >= 0 && wait_ns <= k_cancel_look_ms * 1000000;
		wait_ns = std::min(wait_ns, k_cancel_look_ms * 1000000);
		{
			std::lock_guard<std::mutex> l(e->mu);
			for (auto &[fd, w] : e->watched) {
				if (w.off) continue;
				SOCKET s = SOCKET(fd_socket(fd));
				short want = 0;
				if (s == INVALID_SOCKET) {
					auto d = fd_device_of(fd);
					if (auto t = d->is == fd_device::what::timer ? static_cast<timer_fd *>(d.get()) : nullptr) {
						std::lock_guard<std::mutex> lt(t->mu);
						if (!(w.events & k_in) || !t->due) continue;
						if (t->ran_out(now)) {
							if (n < most && !((w.events & k_et) && w.in_told)) {
								out[n++] = { k_in, w.data };
								w.in_told = true;
								if (w.events & k_oneshot) w.off = true;
							}
						} else wait_ns = std::min(wait_ns, int64_t(t->due - now));
						continue;
					}
					auto v = d->is == fd_device::what::event ? static_cast<event_fd *>(d.get()) : nullptr;
					if (!v) continue;
					s = v->b.s();
				}
				if ((w.events & k_in) && !((w.events & k_et) && w.in_told)) want |= POLLRDNORM;
				if ((w.events & k_out) && !((w.events & k_et) && w.out_told)) want |= POLLWRNORM;
				if (!want) continue;
				p.push_back({ s, want, 0 });
				fds.push_back(fd);
			}
		}
		const int r = WSAPoll(p.data(), ULONG(p.size()), n ? 0 : int((wait_ns + 999999) / 1000000));
		if (r > 0) {
			if (p[0].revents) e->changed.clear();
			std::lock_guard<std::mutex> l(e->mu);
			for (size_t i = 1; i < p.size() && n < most; i++) {
				const short v = p[i].revents;
				if (!v) continue;
				auto it = e->watched.find(fds[i]);
				if (it == e->watched.end()) continue;   // gone meanwhile
				watch &w = it->second;
				uint32_t got = 0;
				if (v & (POLLRDNORM | POLLRDBAND)) got |= k_in;
				if (v & POLLWRNORM) got |= k_out;
				if (v & POLLERR) got |= k_err;
				if (v & POLLHUP) got |= k_hup | (w.events & k_in);
				if (v & POLLNVAL) continue;
				if (got & (k_in | k_err | k_hup)) w.in_told = true;
				if (got & (k_out | k_err | k_hup)) w.out_told = true;
				if (w.events & k_oneshot) w.off = true;
				out[n++] = { got, w.data };
			}
		}
		if (n) return n;
		if (last && (r <= 0 || !p[0].revents) && int64_t(now_ns_monotonic() - start) >= int64_t(timeout) * 1000000) return 0;
	}
}

} // namespace

void register_epoll()
{
#define S(n, f, sig) { n, reinterpret_cast<void *>(&f), sig }
	static const fn_entry fns[] = {
		S("eventfd", l_eventfd, "i:ii"),
		S("timerfd_create", l_timerfd_create, "i:ii"),
		S("timerfd_settime", l_timerfd_settime, "i:iipp"),
		S("epoll_create", l_epoll_create, "i:i"),
		S("epoll_create1", l_epoll_create1, "i:i"),
		S("epoll_ctl", l_epoll_ctl, "i:iiip"),
		S("epoll_wait", l_epoll_wait, "i:ipii"),
	};
#undef S
	provide("libc.so.6", fns, sizeof fns / sizeof fns[0]);
	tell_fd_use(used);
}

} // namespace elf_host
