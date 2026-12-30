// license:BSD-3-Clause

// VPMU's P-ROC subsystem - a game's log: what its programs print, in game.log. A game logs from the thread that plays.
// With the file as its output a line waits for the disk, and a hard disk busy with a big copy takes seconds for one:
// the game stands still, and the board's watchdog turns every coil off. So a program's output is a pipe that one thread
// here always empties, and another writes the file: only that one waits for the disk. What a program had printed when it
// ended, or was ended, is in the pipe or here, and close() writes it.

#ifndef INC_PROC_LOG
#define INC_PROC_LOG

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <poll.h>
#include <unistd.h>
#include <cerrno>
#endif

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <list>
#include <mutex>
#include <string>
#include <thread>

namespace vpmu_proc {

class game_log {
public:
#ifdef _WIN32
	using path = std::wstring;
	using handle = HANDLE;
	static handle none() { return nullptr; }
#else
	using path = std::string;
	using handle = int;
	static handle none() { return -1; }
#endif

	// what may wait for the disk: minutes of a game's log. Past it the oldest half goes (a log's last lines are the ones
	// that tell), and the log has a line that says so
	static constexpr size_t k_most = 4u << 20;

	game_log() = default;
	game_log(const game_log &) = delete;
	game_log &operator=(const game_log &) = delete;
	~game_log() { close(); }

	// a program's output, to start it with and to close once it is started (or not); none() when there is no log. The
	// file (appended to) stays open until close(): a program started again goes on in it
	handle begin(const path &file)
	{
		for (auto r = m_readers.begin(); r != m_readers.end();) {   // of programs that ended
			if (!r->ended) { ++r; continue; }
			r->thread.join();
			r = m_readers.erase(r);
		}
		if (m_file == none() && !open_file(file)) return none();
		handle from = none(), to = none();
		if (!make_pipe(from, to)) return none();
		if (!m_writer.joinable()) {
			m_ending = false;
			m_writer = std::thread([this] { write_file(); });
		}
		m_readers.emplace_back();
		reader &r = m_readers.back();
		r.thread = std::thread([this, from, &r] {
			read_pipe(from);
			close_handle(from);
			r.ended = true;
		});
		return to;
	}

	// the programs ended: the rest of what they printed goes in the file
	void close()
	{
		m_stop = true;
		for (reader &r : m_readers) {
#ifdef _WIN32
			// the pipe ends with the last program that has it; one that is still there is not waited for
			const HANDLE t = r.thread.native_handle();
			for (DWORD wait = 2000; WaitForSingleObject(t, wait) == WAIT_TIMEOUT; wait = 50) CancelSynchronousIo(t);
#endif
			r.thread.join();
		}
		m_readers.clear();
		m_stop = false;
		if (m_writer.joinable()) {
			{
				std::lock_guard<std::mutex> lk(m_mu);
				m_ending = true;
			}
			m_more.notify_one();
			m_writer.join();
		}
		if (m_file != none()) close_handle(m_file);
		m_file = none();
	}

private:
	struct reader {
		std::thread thread;
		std::atomic<bool> ended { false };
	};

	std::list<reader> m_readers;
	std::atomic<bool> m_stop { false };   // the programs ended: a reader ends when its pipe is empty
	std::thread m_writer;
	handle m_file = none();
	std::mutex m_mu;                      // the rest
	std::condition_variable m_more;
	std::string m_waiting;
	uint64_t m_left_out = 0;              // bytes that went, before what waits
	bool m_ending = false;

	void put(const char *data, size_t n)
	{
		{
			std::lock_guard<std::mutex> lk(m_mu);
			try {
				if (m_waiting.size() + n > k_most) {
					const size_t line = m_waiting.find('\n', k_most / 2);
					const size_t gone = line == std::string::npos ? m_waiting.size() : line + 1;
					m_waiting.erase(0, gone);
					m_left_out += gone;
				}
				m_waiting.append(data, n);
			} catch (...) {   // no memory for it
				m_left_out += m_waiting.size() + n;
				m_waiting.clear();
			}
		}
		m_more.notify_one();
	}

	void write_file()
	{
		std::string now;
		for (;;) {
			uint64_t left_out = 0;
			{
				std::unique_lock<std::mutex> lk(m_mu);
				m_more.wait(lk, [this] { return !m_waiting.empty() || m_left_out || m_ending; });
				if (m_waiting.empty() && !m_left_out) return;
				now.clear();
				now.swap(m_waiting);
				left_out = m_left_out;
				m_left_out = 0;
			}
			if (left_out) {
				const std::string gap = "\n[VPMU: the disk did not keep up: " + std::to_string(left_out) + " bytes of the log are left out here]\n";
				write_all(gap.data(), gap.size());
			}
			write_all(now.data(), now.size());
		}
	}

#ifdef _WIN32
	static void close_handle(handle h) { CloseHandle(h); }

	bool open_file(const path &file)
	{
		const HANDLE h = CreateFileW(file.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
			nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
		if (h == INVALID_HANDLE_VALUE) return false;
		m_file = h;
		return true;
	}

	// the program inherits its end alone
	static bool make_pipe(handle &from, handle &to)
	{
		SECURITY_ATTRIBUTES sa { sizeof sa, nullptr, TRUE };
		if (!CreatePipe(&from, &to, &sa, 1 << 16)) return false;
		SetHandleInformation(from, HANDLE_FLAG_INHERIT, 0);
		return true;
	}

	void read_pipe(handle from)
	{
		char buf[1 << 14];
		DWORD n = 0;
		while (ReadFile(from, buf, sizeof buf, &n, nullptr)) if (n) put(buf, n);
	}

	void write_all(const char *data, size_t n)
	{
		while (n) {
			DWORD done = 0;
			if (!WriteFile(m_file, data, DWORD(n), &done, nullptr) || !done) return;   // a full disk: the game plays on
			data += done;
			n -= done;
		}
	}
#else
	static void close_handle(handle h) { ::close(h); }

	bool open_file(const path &file)
	{
		m_file = ::open(file.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
		return m_file >= 0;
	}

	static bool make_pipe(handle &from, handle &to)
	{
		int p[2];
		if (pipe(p) != 0) return false;
		for (const int h : p) fcntl(h, F_SETFD, FD_CLOEXEC);
		from = p[0];
		to = p[1];
		return true;
	}

	void read_pipe(handle from)
	{
		char buf[1 << 14];
		for (;;) {
			pollfd p { from, POLLIN, 0 };
			const int ready = poll(&p, 1, 100);
			if (ready < 0 && errno != EINTR) return;
			if (ready == 0 && m_stop) return;   // empty, and the programs ended
			if (ready <= 0) continue;
			const ssize_t n = read(from, buf, sizeof buf);
			if (n > 0) put(buf, size_t(n));
			else if (n == 0 || errno != EINTR) return;
		}
	}

	void write_all(const char *data, size_t n)
	{
		while (n) {
			const ssize_t done = write(m_file, data, n);
			if (done < 0 && errno == EINTR) continue;
			if (done <= 0) return;   // a full disk: the game plays on
			data += done;
			n -= size_t(done);
		}
	}
#endif
};

} // namespace vpmu_proc

#endif
