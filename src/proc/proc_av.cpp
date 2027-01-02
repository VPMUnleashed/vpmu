// license:BSD-3-Clause

#include "proc_av.h"

#include <cstdio>
#include <mutex>
#include <thread>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#pragma comment(lib, "ws2_32.lib")
#include "../vpmu_common/vpmu_container.h"
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace vpmu_proc {

namespace {

#ifdef _WIN32
using sock_t = SOCKET;
const sock_t k_none = INVALID_SOCKET;
void close_sock(sock_t s) { closesocket(s); }
#else
using sock_t = int;
const sock_t k_none = -1;
void close_sock(sock_t s) { ::close(s); }
#endif

// what a message is: its first key ({"GLOBALS": ..., {"setAttribute": ..., {"<object id>": ...})
std::string first_key(const std::string &line)
{
	const size_t a = line.find('"');
	if (a == std::string::npos) return std::string();
	const size_t b = line.find('"', a + 1);
	return b == std::string::npos ? std::string() : line.substr(a + 1, b - a - 1);
}

} // namespace

struct av_link::impl {
	log_fn log;
	message_fn on_message;
	std::string greeting, trace_path;
	sock_t listener = k_none, client = k_none;
	sock_t host = k_none;   // the game's host: its datagrams (the master volume), read without waiting
	mutable std::mutex mu;   // client, the counts, the trace
	std::thread thread;
	std::atomic<bool> quit { false };
	FILE *trace = nullptr;
	uint64_t received = 0, globals = 0, definitions = 0, attributes = 0, sent = 0, connections = 0;
	int port = 0;
#ifdef _WIN32
	bool wsa = false;
#endif

	void note(const std::string &s) { if (log) log(s); }

	bool send_raw(sock_t s, const std::string &data)
	{
		size_t at = 0;
		while (at < data.size()) {
			const int n = ::send(s, data.data() + at, (int)(data.size() - at), 0);
			if (n <= 0) return false;
			at += (size_t)n;
		}
		return true;
	}

	void from_host()
	{
		if (host == k_none) return;
		char b[1024];
		for (;;) {
			const int n = (int)recvfrom(host, b, sizeof b, 0, nullptr, nullptr);
			if (n <= 0) break;
			if (on_message) on_message(std::string(b, (size_t)n));
		}
	}

	void message(const std::string &line)
	{
		const std::string key = first_key(line);
		{
			std::lock_guard<std::mutex> lk(mu);
			++received;
			if (key == "GLOBALS") ++globals;
			else if (key == "setAttribute") ++attributes;
			else ++definitions;
			if (trace) { fwrite(line.data(), 1, line.size(), trace); fputc('\n', trace); }
		}
		if (on_message) on_message(line);
	}

	// the game's connection, until it closes or the link stops
	void serve(sock_t s)
	{
		int one = 1;
		setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char *)&one, sizeof one);
		{
			std::lock_guard<std::mutex> lk(mu);
			client = s;
			++connections;
		}
		note("display link: the game connected (" + std::to_string(connections) + ")");
		if (on_message) on_message(std::string());   // a connection: the display starts over if it was one before
		{
			std::lock_guard<std::mutex> lk(mu);
			send_raw(s, greeting);
		}
		std::string buf;
		char chunk[65536];
		while (!quit) {
			from_host();
			fd_set r;
			FD_ZERO(&r);
			FD_SET(s, &r);
			timeval tv { 0, 100000 };
			const int ready = select((int)s + 1, &r, nullptr, nullptr, &tv);
			if (ready < 0) break;
			if (ready == 0) continue;
			const int n = recv(s, chunk, sizeof chunk, 0);
			if (n <= 0) break;
			buf.append(chunk, (size_t)n);
			size_t start = 0;
			for (size_t nl; (nl = buf.find('\n', start)) != std::string::npos; start = nl + 1) {
				size_t end = nl;
				while (end > start && (buf[end - 1] == '\r' || buf[end - 1] == ' ')) --end;
				if (end > start) message(buf.substr(start, end - start));
			}
			buf.erase(0, start);
		}
		{
			std::lock_guard<std::mutex> lk(mu);
			client = k_none;
			if (trace) fflush(trace);
		}
		close_sock(s);
		if (!quit) note("display link: the game disconnected");
	}

	void run()
	{
		while (!quit) {
			from_host();
			fd_set r;
			FD_ZERO(&r);
			FD_SET(listener, &r);
			timeval tv { 0, 100000 };
			const int ready = select((int)listener + 1, &r, nullptr, nullptr, &tv);
			if (ready < 0) break;
			if (ready == 0) continue;
			const sock_t s = accept(listener, nullptr, nullptr);
			if (s == k_none) continue;
			serve(s);   // one game at a time, as the cabinet's display program
		}
	}
};

av_link::av_link(log_fn log) : m(new impl)
{
	m->log = std::move(log);
}

av_link::~av_link()
{
	stop();
}

bool av_link::start(int port, const std::string &version, const std::string &trace, message_fn on_message, std::string &error)
{
	stop();
#ifdef _WIN32
	WSADATA wsa;
	if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) { error = "Winsock does not start"; return false; }
	m->wsa = true;
#endif
	m->on_message = std::move(on_message);
	m->greeting = "{\"version\": \"" + version + "\"}\r\n";
	m->port = port;
	m->received = m->globals = m->definitions = m->attributes = m->sent = m->connections = 0;
#ifdef _WIN32
	const vpmu_container::as_game as;   // a game that runs apart reaches only ports made as its own
#endif
	const sock_t l = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (l == k_none) { error = "the display link has no socket"; return false; }
#ifdef _WIN32
	BOOL excl = TRUE;   // no other program shares the port (another VPMU, the maker's display under WSL)
	setsockopt(l, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&excl, sizeof excl);
#else
	int reuse = 1;      // a port in TIME_WAIT from the last game
	setsockopt(l, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof reuse);
#endif
	sockaddr_in a {};
	a.sin_family = AF_INET;
	a.sin_port = htons((unsigned short)port);
	a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	bool bound = bind(l, (const sockaddr *)&a, sizeof a) == 0;
	if (!bound) {   // the game's host sends it to the port the system gives instead
		a.sin_port = 0;
		bound = bind(l, (const sockaddr *)&a, sizeof a) == 0;
	}
	sockaddr_in at {};
#ifdef _WIN32
	int at_size = sizeof at;
#else
	socklen_t at_size = sizeof at;
#endif
	if (!bound || listen(l, 1) != 0 || getsockname(l, (sockaddr *)&at, &at_size) != 0) {
		close_sock(l);
		error = "the display link cannot listen on 127.0.0.1";
		return false;
	}
	a.sin_port = at.sin_port;
	m->port = ntohs(at.sin_port);
	if (m->port != port) m->note("display link: another program has port " + std::to_string(port) + "; it is at " + std::to_string(m->port) + " instead");
	m->listener = l;
	const sock_t u = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (u != k_none && bind(u, (const sockaddr *)&a, sizeof a) == 0) {
#ifdef _WIN32
		u_long on = 1;
		ioctlsocket(u, FIONBIO, &on);
#else
		fcntl(u, F_SETFL, fcntl(u, F_GETFL, 0) | O_NONBLOCK);
#endif
		m->host = u;
	} else {
		if (u != k_none) close_sock(u);
		m->note("display link: no port for the game's master volume (its volume buttons do nothing)");
	}
	if (!trace.empty()) {
		m->trace_path = trace;
		m->trace = fopen(trace.c_str(), "ab");
	}
	m->quit = false;
	m->thread = std::thread([this] { m->run(); });
	m->note("display link: VPMU's display listens on 127.0.0.1:" + std::to_string(m->port) + " (version " + version + ")"
		+ (m->trace ? ", messages in " + trace : std::string()));
	return true;
}

void av_link::stop()
{
	if (m->thread.joinable()) {
		m->quit = true;
		m->thread.join();
	}
	if (m->listener != k_none) { close_sock(m->listener); m->listener = k_none; }
	if (m->host != k_none) { close_sock(m->host); m->host = k_none; }
	if (m->trace) { fclose(m->trace); m->trace = nullptr; }
#ifdef _WIN32
	if (m->wsa) { WSACleanup(); m->wsa = false; }
#endif
}

bool av_link::send(const std::string &json)
{
	std::lock_guard<std::mutex> lk(m->mu);
	if (m->client == k_none) return false;
	if (!m->send_raw(m->client, json + "\r\n")) return false;
	++m->sent;
	return true;
}

int av_link::port() const
{
	return m->port;
}

bool av_link::connected() const
{
	std::lock_guard<std::mutex> lk(m->mu);
	return m->client != k_none;
}

std::string av_link::describe() const
{
	std::lock_guard<std::mutex> lk(m->mu);
	if (!m->port) return "display link: none";
	char s[224];
	snprintf(s, sizeof s, "display link %d: %s, %llu messages from the game (%llu GLOBALS, %llu definitions, %llu setAttribute), %llu sent",
		m->port, m->client != k_none ? "connected" : "not connected", (unsigned long long)m->received,
		(unsigned long long)m->globals, (unsigned long long)m->definitions, (unsigned long long)m->attributes,
		(unsigned long long)m->sent);
	return s;
}

} // namespace vpmu_proc
