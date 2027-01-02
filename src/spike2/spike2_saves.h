// license:BSD-3-Clause

// PinMAME Spike 2 subsystem - the saves of a set with more than one code
//
// A set with a program that chooses the code (spike2_pinmame.cpp) keeps each code's settings, audits and scores apart.
// Its NVRAM file holds them all: first the block of the code played last, which is a whole NVRAM block of its own
// (spike2_linux::nvram()), as a set with one code has it; then what an older VPMU does not read, a list of the others:
//   "S2CS", version 1, count u16, then for each: kind u8 (0 a code's, 1 the one all codes shared), the code's index u16,
//   its title [length u16][bytes], its block [length u32][bytes] - length 0xffffffff: the block the file starts with
// A file without the list is from a VPMU whose codes shared one save: each code starts from that one, so nothing of it
// is lost, and goes its own way from there.
//
// The codes are told apart by their titles in the set's list of codes, so they may change places in an update; a code
// with a new title is the one that was at its place. The program that chooses the code keeps its own files
// (/data/codeselect...) with every block.

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <utility>
#include <vector>

class spike2_saves
{
public:
	using bytes = std::vector<uint8_t>;

	// titles: the codes', in the order of the set's list
	spike2_saves(std::vector<std::string> titles, const uint8_t *data, size_t size) : m_titles(std::move(titles))
	{
		if (!data || !size) return;
		const size_t first = block_size(data, size);
		if (!first) { m_shared.assign(data, data + size); return; } // not one of ours: the machine says so when it starts
		const bytes block(data, data + first);
		m_menu = menu_files(block);
		std::vector<entry> list;
		if (!read_list(data + first, size - first, block, list)) { m_shared = block; return; }
		std::vector<bool> used(list.size(), false);
		const auto take = [&](size_t i, unsigned code) {
			used[i] = true;
			m_blocks[code] = list[i].block;
			if (list[i].first) m_last = int(code);
		};
		for (size_t i = 0; i < list.size(); i++)
			if (list[i].shared) { used[i] = true; m_shared = list[i].block; }
		for (unsigned code = 0; code < m_titles.size(); code++)
			for (size_t i = 0; i < list.size(); i++)
				if (!used[i] && !m_blocks.count(code) && list[i].title == m_titles[code]) take(i, code);
		for (unsigned code = 0; code < m_titles.size(); code++)
			for (size_t i = 0; i < list.size(); i++)
				if (!used[i] && !m_blocks.count(code) && list[i].code == code) take(i, code);
		for (size_t i = 0; i < list.size(); i++)
			if (!used[i]) { list[i].first = false; m_others.push_back(list[i]); } // a code the set has no more: kept, it may come back
	}

	// What a code starts with; empty: a new machine
	bytes of(unsigned code) const
	{
		const auto it = m_blocks.find(code);
		return with_menu_files(it != m_blocks.end() ? it->second : m_shared);
	}

	// What the program that chooses the code starts with: the last code's (it may read that game's volume)
	bytes of_menu() const { return with_menu_files(last_block()); }

	void keep(unsigned code, const bytes &block)
	{
		m_blocks[code] = block;
		m_last = int(code);
	}

	// after the program that chooses the code ran: only its own files are its to change
	void keep_menu(const bytes &block) { m_menu = menu_files(block); }

	// The NVRAM file
	bytes file() const
	{
		bytes out = with_menu_files(last_block());
		std::vector<entry> list;
		if (!m_shared.empty() && block_size(m_shared.data(), m_shared.size())) list.push_back({ true, m_last < 0, 0, std::string(), m_shared });
		for (const auto &b : m_blocks) list.push_back({ false, int(b.first) == m_last, b.first, title(b.first), b.second });
		for (const entry &e : m_others) list.push_back(e);
		if (out.empty() || list.empty()) return out;
		for (const char c : { 'S', '2', 'C', 'S' }) out.push_back(uint8_t(c));
		out.push_back(1);
		put(out, list.size(), 2);
		for (const entry &e : list) {
			out.push_back(e.shared ? 1 : 0);
			put(out, e.code, 2);
			put(out, e.title.size(), 2);
			out.insert(out.end(), e.title.begin(), e.title.end());
			put(out, e.first ? 0xffffffffu : e.block.size(), 4);
			if (!e.first) out.insert(out.end(), e.block.begin(), e.block.end());
		}
		return out;
	}

	// The titles of a list of codes (images.conf): image=<device>|<title>|...
	static std::vector<std::string> titles_of(const std::string &conf)
	{
		std::vector<std::string> out;
		for (size_t at = 0; at < conf.size(); ) {
			size_t end = conf.find('\n', at);
			if (end == std::string::npos) end = conf.size();
			std::string line = conf.substr(at, end - at);
			at = end + 1;
			while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
			const size_t key = line.find_first_not_of(" \t");
			if (key == std::string::npos || line.compare(key, 5, "image") != 0) continue;
			const size_t eq = line.find_first_not_of(" \t", key + 5);
			if (eq == std::string::npos || line[eq] != '=') continue;
			const size_t bar = line.find('|', eq);
			std::string t = bar == std::string::npos ? std::string() : line.substr(bar + 1, line.find('|', bar + 1) - bar - 1);
			if (t.size() > 1000) t.resize(1000);
			out.push_back(t);
		}
		return out;
	}

private:
	struct entry
	{
		bool shared = false, first = false;
		unsigned code = 0;
		std::string title;
		bytes block;
	};

	static size_t get(const uint8_t *p, int n)
	{
		size_t v = 0;
		for (int i = 0; i < n; i++) v |= size_t(p[i]) << (8 * i);
		return v;
	}
	static void put(bytes &out, size_t v, int n)
	{
		for (int i = 0; i < n; i++) out.push_back(uint8_t(v >> (8 * i)));
	}

	// An NVRAM block's length where one starts: "S1ST", version, then the written files and the EEPROMs, each
	// [length u32][bytes]. 0: none there
	static constexpr size_t HEAD = 5;
	static size_t block_size(const uint8_t *data, size_t size)
	{
		if (size < HEAD || std::memcmp(data, "S1ST", 4) != 0) return 0;
		size_t p = HEAD;
		for (int part = 0; part < 2; part++) {
			if (size - p < 4) return 0;
			const size_t n = get(data + p, 4);
			p += 4;
			if (size - p < n) return 0;
			p += n;
		}
		return p;
	}

	static bool read_list(const uint8_t *p, size_t left, const bytes &first, std::vector<entry> &list)
	{
		if (left < 7 || std::memcmp(p, "S2CS", 4) != 0 || p[4] != 1) return false;
		size_t count = get(p + 5, 2);
		p += 7; left -= 7;
		while (count--) {
			if (left < 5) return false;
			entry e;
			e.shared = p[0] == 1;
			e.code = unsigned(get(p + 1, 2));
			const size_t n = get(p + 3, 2);
			p += 5; left -= 5;
			if (left < n + 4) return false;
			e.title.assign(reinterpret_cast<const char *>(p), n);
			p += n; left -= n;
			const size_t size = get(p, 4);
			p += 4; left -= 4;
			if (size == 0xffffffffu) {
				e.first = true;
				e.block = first;
			} else {
				if (left < size) return false;
				e.block.assign(p, p + size);
				p += size; left -= size;
			}
			list.push_back(std::move(e));
		}
		return true;
	}

	// The written files of a block (spike1_vfs::save()): 5 bytes, then records [kind u8][path, length u16][data, length u32]
	struct record { size_t at, size; bool menu; };
	static std::vector<record> records(const bytes &block)
	{
		std::vector<record> out;
		const size_t end = HEAD + 4 + get(&block[HEAD], 4);
		for (size_t p = HEAD + 4 + 5; p + 3 <= end; ) {
			const size_t path = get(&block[p + 1], 2);
			if (p + 3 + path + 4 > end) break;
			const size_t data = get(&block[p + 3 + path], 4);
			const size_t size = 3 + path + 4 + data;
			if (data > end || p + size > end) break;
			static const char MENU[] = "/data/codeselect";
			out.push_back({ p, size, path >= sizeof(MENU) - 1 && std::memcmp(&block[p + 3], MENU, sizeof(MENU) - 1) == 0 });
			p += size;
		}
		return out;
	}

	static bytes menu_files(const bytes &block)
	{
		bytes out;
		if (!block_size(block.data(), block.size())) return out;
		for (const record &r : records(block))
			if (r.menu) out.insert(out.end(), block.begin() + std::ptrdiff_t(r.at), block.begin() + std::ptrdiff_t(r.at + r.size));
		return out;
	}

	// A block with the chooser's files as they are now in place of its own. An empty one (a new machine): those alone
	bytes with_menu_files(const bytes &block) const
	{
		if (!block.empty() && !block_size(block.data(), block.size())) return block;
		if (block.empty() && m_menu.empty()) return block;
		bytes files, eeproms;
		if (block.empty()) {
			files = { 'S', '1', 'N', 'V', 1 };
		} else {
			const size_t n = get(&block[HEAD], 4);
			files.assign(block.begin() + HEAD + 4, block.begin() + std::ptrdiff_t(HEAD + 4 + (n < 5 ? n : 5)));
			for (const record &r : records(block))
				if (!r.menu) files.insert(files.end(), block.begin() + std::ptrdiff_t(r.at), block.begin() + std::ptrdiff_t(r.at + r.size));
			eeproms.assign(block.begin() + std::ptrdiff_t(HEAD + 4 + n + 4), block.end());
		}
		files.insert(files.end(), m_menu.begin(), m_menu.end());
		bytes out = { 'S', '1', 'S', 'T', 1 };
		put(out, files.size(), 4);
		out.insert(out.end(), files.begin(), files.end());
		put(out, eeproms.size(), 4);
		out.insert(out.end(), eeproms.begin(), eeproms.end());
		return out;
	}

	const bytes &last_block() const
	{
		const auto it = m_last < 0 ? m_blocks.end() : m_blocks.find(unsigned(m_last));
		return it != m_blocks.end() ? it->second : m_shared;
	}
	std::string title(unsigned code) const { return code < m_titles.size() ? m_titles[code] : std::string(); }

	std::vector<std::string> m_titles;
	std::map<unsigned, bytes> m_blocks; // each code's, once it was played
	bytes m_shared;                     // the one the codes shared, for those not played since
	std::vector<entry> m_others;        // of codes the set has no more
	bytes m_menu;                       // the chooser's own files, as records
	int m_last = -1;                    // the code played last
};
