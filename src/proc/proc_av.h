// license:BSD-3-Clause
//
// VPMU's P-ROC subsystem - the display link of an American Pinball game (Hot Wheels): VPMU's own stand-in for the
// cabinet's display program (a Linux program of the maker's). The game reaches it over TCP at
// 127.0.0.1:<port> (16726) with newline-delimited JSON, \r\n: the display greets {"version": "<v>"}, and the game
// only counts the link as ready once it has; then the game sends GLOBALS, its objects' definitions and setAttribute,
// and the display sends frameCallback (an object reached a frame it asked about) and keyEvent. The game connects again
// every few seconds while nothing listens, and each try stalls its loop, so the link listens before the game starts.
// The game's host (proc_host.py) tells the display the master volume the game sets with amixer: a datagram to the
// same port, {"vpmu": {"masterVolume": 0..1}}, passed on as a message.
// Portable (Winsock or POSIX sockets).

#ifndef VPMU_PROC_AV_H
#define VPMU_PROC_AV_H

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace vpmu_proc {

class av_link {
public:
	using log_fn = std::function<void(const std::string &line)>;
	// each message the game sends, a line of JSON without its \r\n, from the link's thread; an empty line when the
	// game connects
	using message_fn = std::function<void(const std::string &line)>;
	explicit av_link(log_fn log);
	~av_link();
	av_link(const av_link &) = delete;
	av_link &operator=(const av_link &) = delete;

	// listens on 127.0.0.1:port, or any free port when another program has that one (port()), and greets the game with
	// version. trace: a file every message goes in (empty: none)
	bool start(int port, const std::string &version, const std::string &trace, message_fn on_message, std::string &error);
	void stop();
	// a message to the game (one JSON object, without \r\n); false when it is not connected
	bool send(const std::string &json);
	bool connected() const;
	int port() const;   // where it listens
	// a line: the link, what came and went
	std::string describe() const;

private:
	struct impl;
	std::unique_ptr<impl> m;
};

} // namespace vpmu_proc

#endif
