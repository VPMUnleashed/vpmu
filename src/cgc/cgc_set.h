// license:BSD-3-Clause

// PinMAME Chicago Gaming subsystem - a title's ROM set, read on demand
//
// A set is a stored zip or a folder holding the files the game reads, each under root/ at its path
// on the machine (scripts/cgc/make_pf_romset.py). PinMAME loads only the small ones as ROMs (the
// program, its PRU firmware, the libraries); the rest - hundreds of MB of sound banks - is mapped
// here and read by the operating system when the game touches it, so a set starts in seconds and
// needs no memory of its own.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

class cgc_set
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

	cgc_set() = default;
	~cgc_set();
	cgc_set(const cgc_set &) = delete;
	cgc_set &operator=(const cgc_set &) = delete;

	// A .zip file (stored, ZIP64 when over 4 GB) or a folder; false with a reason
	bool open(const std::string &path, std::string &error);
	const std::vector<entry> &entries() const { return m_entries; }
	uint64_t total() const;

	// The bytes of the zip entry whose local header is at `header`; null when it is not one
	static const uint8_t *zip_data(const uint8_t *header);

private:
	struct mapping { void *view; size_t size; };
	std::vector<mapping> m_maps;
	std::vector<entry> m_entries;

	const uint8_t *map(const std::string &path, size_t &size, std::string &error);
	bool open_zip(const std::string &path, std::string &error);
	bool open_folder(const std::string &path, std::string &error);
};
