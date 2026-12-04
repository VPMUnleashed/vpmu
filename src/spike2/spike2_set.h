// license:BSD-3-Clause

// PinMAME Spike 2 subsystem - a title's ROM set, read on demand
//
// A set is a stored zip (scripts/spike2/make_romset.py) or a folder holding the same files under
// the same paths: the game folder's files as they are (game, image.bin, assets/...), the root
// partition's under root/, the boot partition's kernel under boot/ (the game checks it while it
// stands idle). PinMAME loads only the small ones as ROMs (the program, the node
// firmware, the libraries); the rest - gigabytes of clips, scenes and images - is mapped here and
// read by the operating system when the game touches it, so a set starts in seconds and needs no
// memory of its own.

#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

class spike2_set
{
public:
	struct entry
	{
		std::string name;      // its path in the set, '/' separated: assets/lcd/..., root/lib/libc.so.6
		const uint8_t *data;   // in a mapping that lives as long as the set
		size_t size;
		// in a zip, `data` is the entry's local header, which this reads for where the bytes are -
		// when the game first opens the file: reading all of them up front is a disk seek for
		// each of a thousand files
		const uint8_t *(*resolve)(const uint8_t *);
	};

	spike2_set() = default;
	~spike2_set();
	spike2_set(const spike2_set &) = delete;
	spike2_set &operator=(const spike2_set &) = delete;

	// A .zip file (stored, ZIP64 when over 4 GB) or a folder; false with a reason
	bool open(const std::string &path, std::string &error);
	const std::vector<entry> &entries() const { return m_entries; }
	uint64_t total() const;

	// Where the machine sees a set file: root/... on the root partition, boot/... on the boot
	// partition where the game mounts it (/mnt/boot: it checks the kernel there), the rest in the
	// game folder
	static std::string guest_path(const std::string &name, const std::string &game_folder);
	// The bytes of the zip entry whose local header is at `header`; null when it is not one
	static const uint8_t *zip_data(const uint8_t *header);

	// Has the operating system read [data, data + size) of an open set's files now, on a thread of
	// that set's own, so the machine's thread finds those bytes in memory when it comes to them: a
	// clip's next pictures, which the decoder reading them itself waited for (from a USB disk about
	// 0.1 s a MB, the machine stopped meanwhile). Bytes in no open set are left alone
	static void read_ahead(const uint8_t *data, size_t size);

private:
	struct mapping { void *view; size_t size; };
	std::vector<mapping> m_maps;
	std::vector<entry> m_entries;

	// the read-ahead: ranges waiting, and the thread reading them, there while it has any
	std::mutex m_ahead_lock;
	std::deque<std::pair<const uint8_t *, size_t>> m_ahead;
	std::thread m_reader;
	bool m_reading = false, m_closing = false;
	bool holds(const uint8_t *data, size_t size) const;
	void queue_ahead(const uint8_t *data, size_t size);
	void read_queued();

	const uint8_t *map(const std::string &path, size_t &size, std::string &error);
	bool open_zip(const std::string &path, std::string &error);
	bool open_folder(const std::string &path, std::string &error);
};
