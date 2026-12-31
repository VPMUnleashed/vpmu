// license:BSD-3-Clause

#include "proc_link.h"

#include <chrono>
#include <cstdio>
#include <random>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#pragma comment(lib, "ws2_32.lib")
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
using native_t = SOCKET;
using socklen = int;
native_t native(intptr_t s) { return s < 0 ? INVALID_SOCKET : SOCKET(s); }
intptr_t wrap(native_t s) { return s == INVALID_SOCKET ? -1 : intptr_t(s); }
void close_socket(intptr_t s) { if (s >= 0) closesocket(native(s)); }
constexpr int k_send_flags = 0;
#else
using native_t = int;
using socklen = socklen_t;
native_t native(intptr_t s) { return int(s); }
intptr_t wrap(native_t s) { return s; }
void close_socket(intptr_t s) { if (s >= 0) ::close(int(s)); }
#ifdef MSG_NOSIGNAL
constexpr int k_send_flags = MSG_NOSIGNAL;
#else
constexpr int k_send_flags = 0;   // macOS: SO_NOSIGPIPE on the socket instead
#endif
#endif

int64_t now_ms()
{
	using namespace std::chrono;
	return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

// one socket readable within ms
bool readable(intptr_t s, int ms)
{
	fd_set rd;
	FD_ZERO(&rd);
	FD_SET(native(s), &rd);
	timeval tv { ms / 1000, (ms % 1000) * 1000 };
	return select(int(native(s)) + 1, &rd, nullptr, nullptr, &tv) > 0;
}

void no_sigpipe(intptr_t s)
{
#if defined(SO_NOSIGPIPE)
	int one = 1;
	setsockopt(native(s), SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#else
	(void)s;
#endif
}

} // namespace

bool link::open(std::string &error)
{
	if (m_run) return true;
#ifdef _WIN32
	WSADATA wsa;
	if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) { error = "Winsock does not start"; return false; }
#endif
	const native_t l = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	m_listener = wrap(l);
	if (m_listener == k_none) { error = "no socket for the board's link"; return false; }
	sockaddr_in a {};
	a.sin_family = AF_INET;
	a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
	a.sin_port = 0;
	socklen len = sizeof a;
	if (bind(l, reinterpret_cast<sockaddr *>(&a), sizeof a) != 0 || listen(l, 4) != 0
	 || getsockname(l, reinterpret_cast<sockaddr *>(&a), &len) != 0) {
		error = "the board's link cannot listen on 127.0.0.1";
		close_socket(m_listener);
		m_listener = k_none;
		return false;
	}
	m_port = ntohs(a.sin_port);
	std::random_device rd;
	char token[40];
	snprintf(token, sizeof token, "%08x%08x%08x%08x", rd(), rd(), rd(), rd());
	m_token = token;
	m_stats = stats();
	m_run = true;
	m_thread = std::thread(&link::run, this);
	return true;
}

void link::close()
{
	m_run = false;
	if (m_thread.joinable()) m_thread.join();
	std::lock_guard<std::mutex> lk(m_mu);
	close_socket(m_client);
	close_socket(m_listener);
	close_socket(m_original);
	close_socket(m_topper);
	m_client = m_listener = m_original = m_topper = k_none;
	m_original_new = m_topper_there = false;
	m_topper_in.clear();
	m_in.clear();
	m_notes.clear();
	m_stats.up = false;
}

std::string link::address() const
{
	return "tcp:127.0.0.1:" + std::to_string(m_port) + "#" + m_token;
}

void link::note(const std::string &line)
{
	std::lock_guard<std::mutex> lk(m_mu);
	m_notes.push_back(line);
}

// the first line a new connection sends must begin with the token; it has two seconds
link::caller link::check_token(socket_t s, std::string &what)
{
	const std::string ask = m_token + " original ";
	std::string got;
	const int64_t until = now_ms() + 2000;
	while (got.size() < 1024 && now_ms() < until) {
		if (!readable(s, 50)) continue;
		char c;
		if (recv(native(s), &c, 1, 0) != 1) return caller::refused;
		if (c != '\n') {
			got += c;
			continue;
		}
		if (got == m_token) return caller::board;
		if (got == m_token + " topper") return caller::topper;
		if (got.size() <= ask.size() || got.compare(0, ask.size(), ask) != 0) return caller::refused;
		what = got.substr(ask.size());
		return caller::original;
	}
	return caller::refused;
}

void link::wait_answer_delay()
{
#ifdef _WIN32
	// 0x00000002: CREATE_WAITABLE_TIMER_HIGH_RESOLUTION (Windows 10 1803); a plain sleep may take 15 ms
	static thread_local HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002, TIMER_ALL_ACCESS);
	if (timer) {
		LARGE_INTEGER due;
		due.QuadPart = -int64_t(m_delay_us) * 10;
		if (SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) { WaitForSingleObject(timer, INFINITE); return; }
	}
#endif
	std::this_thread::sleep_for(std::chrono::microseconds(m_delay_us));
}

void link::run()
{
	std::vector<uint8_t> buf(16384);
	while (m_run) {
		socket_t client;
		{
			std::lock_guard<std::mutex> lk(m_mu);
			client = m_client;
		}
		fd_set rd;
		FD_ZERO(&rd);
		FD_SET(native(m_listener), &rd);
		int top = int(native(m_listener));
		if (client != k_none) {
			FD_SET(native(client), &rd);
			if (int(native(client)) > top) top = int(native(client));
		}
		socket_t asker, topper;
		{
			std::lock_guard<std::mutex> lk(m_mu);
			asker = m_original;
			topper = m_topper;
		}
		if (topper != k_none) {
			FD_SET(native(topper), &rd);
			if (int(native(topper)) > top) top = int(native(topper));
		}
		if (asker != k_none) {
			FD_SET(native(asker), &rd);
			if (int(native(asker)) > top) top = int(native(asker));
		}
		timeval tv { 0, 20000 };
		if (select(top + 1, &rd, nullptr, nullptr, &tv) <= 0) continue;
		if (FD_ISSET(native(m_listener), &rd)) {
			const socket_t s = wrap(accept(native(m_listener), nullptr, nullptr));
			if (s != k_none) {
				std::string what;
				const caller who = check_token(s, what);
				if (who == caller::original) {
					no_sigpipe(s);
					socket_t old;
					{
						std::lock_guard<std::mutex> lk(m_mu);
						old = m_original;
						m_original = s;
						m_original_what = what;
						m_original_new = true;
						m_notes.push_back("the game asks for its original game: " + what);
					}
					close_socket(old);
					continue;
				}
				if (who == caller::topper) {
					socket_t old;
					{
						std::lock_guard<std::mutex> lk(m_mu);
						old = m_topper;
						m_topper = s;
						m_topper_there = true;
						m_notes.push_back(old != k_none ? "the game opened its topper's line again" : "the game opened its topper's line");
					}
					close_socket(old);
					continue;
				}
				if (who == caller::board) {
					int one = 1;
					setsockopt(native(s), IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&one), sizeof one);
					no_sigpipe(s);
					socket_t old;
					{
						std::lock_guard<std::mutex> lk(m_mu);
						old = m_client;
						m_client = s;
						m_in.clear();
						m_fresh = true;
						m_stats.connects++;
						m_stats.up = true;
						m_notes.push_back(old != k_none ? "the game opened its board again (the old link is closed)" : "the game opened its board");
					}
					close_socket(old);
					continue;   // read the new one on the next round
				}
				close_socket(s);
				std::lock_guard<std::mutex> lk(m_mu);
				m_stats.refused++;
			}
		}
		if (asker != k_none && FD_ISSET(native(asker), &rd)) {
			char c[64];
			const int n = int(recv(native(asker), c, sizeof c, 0));
			if (n <= 0) {
				std::lock_guard<std::mutex> lk(m_mu);
				if (m_original == asker) {
					close_socket(asker);
					m_original = k_none;
					m_notes.push_back("the game no longer waits for its original game");
				}
			}
		}
		if (topper != k_none && FD_ISSET(native(topper), &rd)) {
			char c[256];
			const int n = int(recv(native(topper), c, sizeof c, 0));
			std::lock_guard<std::mutex> lk(m_mu);
			if (m_topper == topper) {
				if (n > 0) m_topper_in.append(c, size_t(n));
				else {
					close_socket(topper);
					m_topper = k_none;
					m_notes.push_back("the game closed its topper's line");
				}
			}
		}
		if (client != k_none && FD_ISSET(native(client), &rd)) {
			const int n = int(recv(native(client), reinterpret_cast<char *>(buf.data()), int(buf.size()), 0));
			if (n > 0 && m_delay_us) wait_answer_delay();
			std::lock_guard<std::mutex> lk(m_mu);
			if (m_client != client) continue;
			if (n > 0) {
				m_in.insert(m_in.end(), buf.begin(), buf.begin() + n);
				m_stats.bytes_in += unsigned(n);
				do_requests_locked();
			}
			else {
				close_socket(client);
				m_client = k_none;
				m_stats.up = false;
				m_notes.push_back("the game closed its board");
			}
		}
	}
}

void link::take(std::vector<uint8_t> &in, bool &fresh, std::vector<std::string> &notes)
{
	std::lock_guard<std::mutex> lk(m_mu);
	in.swap(m_in);
	m_in.clear();
	if (!in.empty()) m_taken = true;
	notes.swap(m_notes);
	m_notes.clear();
	fresh = m_fresh;
	m_fresh = false;
}

void link::send(const std::vector<uint8_t> &out)
{
	if (out.empty()) return;
	std::lock_guard<std::mutex> lk(m_mu);
	send_locked(out);
}

void link::answered(bool whole)
{
	std::lock_guard<std::mutex> lk(m_mu);
	m_taken = !whole;
	do_requests_locked();   // those that came meanwhile
}

void link::do_requests_locked()
{
	if (!m_requests || m_taken || m_fresh || m_in.empty()) return;
	m_request_out.clear();
	const size_t used = m_requests(m_in.data(), m_in.size(), m_request_out);
	if (!used) return;
	m_in.erase(m_in.begin(), m_in.begin() + ptrdiff_t(used));
	send_locked(m_request_out);
}

void link::send_locked(const std::vector<uint8_t> &out)
{
	if (out.empty() || m_client == k_none) return;
	size_t sent = 0;
	while (sent < out.size()) {
		const int n = int(::send(native(m_client), reinterpret_cast<const char *>(out.data() + sent), int(out.size() - sent), k_send_flags));
		if (n <= 0) break;
		sent += size_t(n);
	}
	m_stats.bytes_out += sent;
}

bool link::original_take(std::string &what)
{
	std::lock_guard<std::mutex> lk(m_mu);
	if (!m_original_new) return false;
	m_original_new = false;
	what = m_original_what;
	return true;
}

bool link::original_waiting()
{
	std::lock_guard<std::mutex> lk(m_mu);
	return m_original != k_none;
}

void link::original_end(int code)
{
	std::lock_guard<std::mutex> lk(m_mu);
	m_original_new = false;
	if (m_original == k_none) return;
	const std::string line = "end " + std::to_string(code) + "\n";
	::send(native(m_original), line.data(), int(line.size()), k_send_flags);
	close_socket(m_original);
	m_original = k_none;
}

void link::original_send(const std::string &line)
{
	std::lock_guard<std::mutex> lk(m_mu);
	if (m_original == k_none) return;
	const std::string out = line + "\n";
	size_t sent = 0;
	while (sent < out.size()) {
		const int n = int(::send(native(m_original), out.data() + sent, int(out.size() - sent), k_send_flags));
		if (n <= 0) break;
		sent += size_t(n);
	}
}

bool link::topper_take(std::string &bytes)
{
	bytes.clear();
	std::lock_guard<std::mutex> lk(m_mu);
	bytes.swap(m_topper_in);
	return m_topper_there;
}

link::stats link::get_stats()
{
	std::lock_guard<std::mutex> lk(m_mu);
	return m_stats;
}

} // namespace vpmu_proc
