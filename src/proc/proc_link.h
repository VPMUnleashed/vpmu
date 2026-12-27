// license:BSD-3-Clause

// VPMU's P-ROC subsystem - the board's link to the game's process.
//
// The game reaches its board through libpinproc and our stand-in for the USB chip's library (src/proc/ftd2xx on
// Windows), which carries the board's bytes over TCP to 127.0.0.1, where this link listens on a port of the
// system's choosing. The stand-in proves it is ours with a token it was given (its first line on the link), so
// nothing else on the machine can talk to the board. A new connection with the token replaces the old one (the
// game closes and opens its board again when it restarts).
//
// A thread of the link's own takes the bytes as they come; the machine's thread takes them from it and sends the
// board's answers back. Windows, Linux and macOS.

#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace vpmu_proc {

class link {
public:
	struct stats {
		uint64_t bytes_in = 0, bytes_out = 0, connects = 0, refused = 0;
		bool up = false;
	};

	link() = default;
	~link() { close(); }
	link(const link &) = delete;
	link &operator=(const link &) = delete;

	// listens on 127.0.0.1 and makes a fresh token; false with the reason in error when it cannot
	bool open(std::string &error);
	void close();
	bool is_open() const { return m_run; }

	// what the game's side is given to find the board: "tcp:127.0.0.1:<port>#<token>"
	std::string address() const;

	// from the machine's thread: the bytes since the last call, whether a new connection came since then (the
	// board starts its word stream afresh), and lines for the log
	void take(std::vector<uint8_t> &in, bool &fresh, std::vector<std::string> &notes);
	// the board's answers, to the game when it is connected
	void send(const std::vector<uint8_t> &out);
	stats get_stats();

	// requests answered as they come, on the link's thread, not when the machine next looks (up to a frame later):
	// fn gets the bytes that wait, adds its answers to out and returns how many of the bytes it took, 0 for any the
	// machine must do. It is not asked while the machine has bytes it took and has not answered, so the answers keep
	// their order: the machine calls answered() once it has sent its own (false: it holds part of a frame). Set
	// before open()
	using request_fn = std::function<size_t(const uint8_t *in, size_t n, std::vector<uint8_t> &out)>;
	void set_requests(request_fn fn) { m_requests = std::move(fn); }
	void answered(bool whole);

private:
	using socket_t = intptr_t;
	static constexpr socket_t k_none = -1;

	void run();
	bool check_token(socket_t s);
	void note(const std::string &line);
	void send_locked(const std::vector<uint8_t> &out);
	void do_requests_locked();

	socket_t m_listener = k_none;
	socket_t m_client = k_none;   // the game's, once it gave the token
	int m_port = 0;
	std::string m_token;
	std::mutex m_mu;               // m_client, m_in, m_notes, m_fresh, m_stats
	std::vector<uint8_t> m_in;
	std::vector<std::string> m_notes;
	bool m_fresh = false;
	bool m_taken = false;          // the machine took bytes and has not answered them all
	request_fn m_requests;
	std::vector<uint8_t> m_request_out;
	stats m_stats;
	std::atomic<bool> m_run { false };
	std::thread m_thread;
};

} // namespace vpmu_proc
