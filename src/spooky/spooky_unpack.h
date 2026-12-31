// license:BSD-3-Clause
//
// A set given as a folder or as <set>.zip, as VPMU's ROM builder writes it (stored or deflated). A zip is unpacked
// once, on a thread of its own, into the folder beside it, every file's CRC checked; a mark file in the folder
// (vpmu-unpacked.txt) ties it to that zip, and a changed zip is unpacked again. A folder with no mark is the user's
// own and is used as it is. Spooky Pinball's Unity games (spooky_pinmame.cpp) and the P-ROC machines (proc_game.cpp)
// take their sets this way. Windows, Linux and macOS. The builder's zips record no Unix modes: on Linux and macOS a
// file that is a program (ELF, Mach-O, or a script starting "#!") is made executable, every other file 0644.

#ifndef INC_SPOOKY_UNPACK
#define INC_SPOOKY_UNPACK

#include <atomic>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

namespace spooky_unpack {

// A set as one file. True: the game runs from <set>.zip as it is, not unpacked - the zip is there, every file in it
// stored (as the ROM builder writes it), and no folder of the user's own is beside it (that one is used as it is).
// note says why not, or what is beside it that is no longer used
bool one_file(const std::string &folder, const std::string &zip, std::string &note);
// whether the zip has the file or folder (a folder's name ends in '/'); false when it does not or cannot be read
bool zip_has(const std::string &zip, const std::string &name);
// where the zip has each of its files: from its local header on, with the bytes after it
struct place {
	std::string name;
	uint64_t at = 0, size = 0;
};
bool zip_places(const std::string &zip, std::vector<place> &out);
// the zip's files below prefix ("player/windows/") into the folder to, as they lie below it, every file's CRC checked;
// a file there already of the same size is kept. copied: how many were not; false with why. skip: a part of it to leave
bool zip_copy_out(const std::string &zip, const std::string &prefix, const std::string &to, int &copied, std::string &error,
	const std::string &skip = std::string());

// A file the game needs in its state folder before its first boot, from the set: target (UTF-8) made from name, a
// file of the set's game/ ("code/config/..."), out of the zip (CRC checked) or the set's folder. A target there
// already is kept. made: whether it was made; false with why
bool seed_file(const std::string &set_or_zip, bool zip, const std::string &name, const std::string &target, bool &made,
	std::string &error);
// a small file of the set's game/ (name as above) as it is; false with why
bool read_file(const std::string &set_or_zip, bool zip, const std::string &name, std::string &out, std::string &error);
// the same as seed_file for a file whose content is VPMU's own (a setting the game starts with)
bool seed_text(const std::string &text, const std::string &target, bool &made, std::string &error);
// Unity's Windows player for a game run from its zip: once beside VPMU for every game of that Unity version, in
// <libdir>/unity/<version>/ (player). The ROM builder puts it there when it makes the set; a set that holds one
// under player/windows/ (an earlier builder's) has it put there from the zip (but its python/).
// note: a line for the log, empty for none; false with why
bool unity_player(const std::string &libdir, const std::string &version, const std::string &zip, std::string &player,
	std::string &note, std::string &error);

class set_unpack {
public:
	set_unpack() = default;
	~set_unpack() { stop(); }
	set_unpack(const set_unpack &) = delete;
	set_unpack &operator=(const set_unpack &) = delete;

	enum { use_folder = 0, unpacking = 1, missing = -1 };
	// The set's folder (UTF-8) and its zip (empty for none). use_folder: the folder is ready as it is (note may
	// say why the zip beside it is not read); unpacking: the zip is being unpacked into it, poll state(); missing:
	// neither is there (note says so)
	int begin(const std::string &folder, const std::string &zip, std::string &note);
	// 0 nothing begun, 1 unpacking, 2 done, 3 failed (error())
	int state() const { return m_state; }
	uint64_t done() const { return m_done; }
	uint64_t total() const { return m_total; }
	int percent() const { const uint64_t t = m_total; return t ? int(m_done * 100 / t) : 0; }
	// a new tenth of the way since the last call: 0-10; -1 when none
	int new_tenth();
	const std::string &error() const { return m_error; }
	// once state() is 2 or 3: the thread joined, back to 0
	void finish();
	// cut short (or after finish): back to 0
	void stop();

private:
	bool unpack(std::string &error);

	std::thread m_thread;
	std::atomic<int> m_state { 0 };
	std::atomic<bool> m_cancel { false };
	std::atomic<uint64_t> m_done { 0 }, m_total { 0 };
	int m_said = -1;
#ifdef _WIN32
	std::wstring m_zip, m_folder;
#else
	std::string m_zip, m_folder;
#endif
	std::string m_error;
};

} // namespace spooky_unpack

#endif
