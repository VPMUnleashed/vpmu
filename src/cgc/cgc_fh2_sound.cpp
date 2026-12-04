// license:BSD-3-Clause

// PinMAME Chicago Gaming subsystem - FunHouse 2.0's PinSound XL board. See cgc_fh2_sound.h

#include "cgc_fh2_sound.h"
#include "cgc_pinsound.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace {
const char *const NAMES[4] = { "music", "sfx", "voice", "jingle" };
// the machine's volume (#XLVOL, 0-99) as a level: 25 is full scale, the game's default 13 about half
constexpr double VOLUME_FULL = 25.0;
// the classic game's volume (0-31) on that scale: its factory 12 is the kit's 13
constexpr double WPC_VOLUME = 13.0 / 12.0;

int category_of(const std::string &name)
{
	for (int c = 0; c < 4; c++) if (name == NAMES[c]) return c;
	return -1;
}
}

cgc_fh2_sound::~cgc_fh2_sound()
{
	for (auto &v : m_voices) cgc_ogg_close(v.dec);
}

bool cgc_fh2_sound::open_pack(const uint8_t *data, size_t size, std::string &why)
{
	static const char MAGIC[] = "PINSOUNDPSPACK";
	if (!data || size < 64) { why = "too short"; return false; }
	const uint8_t key = uint8_t(data[0] ^ 'P');
	for (size_t i = 0; i < sizeof(MAGIC) - 1; i++)
		if (uint8_t(data[i] ^ key) != uint8_t(MAGIC[i])) { why = "not a PinSound pack"; return false; }
	// the manifest: a few header lines, a line a member up to EOM, the members after it
	const size_t look = std::min<size_t>(size, 4u << 20);
	std::string text(look, '\0');
	for (size_t i = 0; i < look; i++) text[i] = char(data[i] ^ key);
	const size_t eom = text.find("\nEOM\n");
	if (eom == std::string::npos) { why = "no end to its manifest"; return false; }
	const size_t base = eom + 5;
	pack p;
	p.data = data;
	p.size = size;
	p.key = key;
	{ // its name: the third line
		size_t a = text.find('\n');
		a = a == std::string::npos ? a : text.find('\n', a + 1);
		const size_t b = a == std::string::npos ? a : text.find('\n', a + 1);
		if (b != std::string::npos && b < eom) p.name = text.substr(a + 1, b - a - 1);
	}
	struct entry { int type; std::string path; uint64_t off, len; uint32_t addr; };
	std::vector<entry> entries;
	for (size_t at = 0; at < eom; ) {
		size_t nl = text.find('\n', at);
		if (nl == std::string::npos || nl > eom) nl = eom;
		const std::string line = text.substr(at, nl - at);
		at = nl + 1;
		if (line.rfind("type\t", 0) != 0) continue;
		auto field = [&](const char *name) {
			const size_t f = line.find(std::string(name) + "\t");
			if (f == std::string::npos) return std::string();
			const size_t from = f + std::strlen(name) + 1, to = line.find('|', from);
			return line.substr(from, to == std::string::npos ? std::string::npos : to - from);
		};
		entry e{ std::atoi(field("type").c_str()), field("filepath"), std::strtoull(field("offset").c_str(), nullptr, 10),
			std::strtoull(field("size").c_str(), nullptr, 10), uint32_t(std::strtoul(field("addr").c_str(), nullptr, 10)) };
		if (e.path.size() < 3 || !e.len || base + e.off + e.len > size) continue;
		entries.push_back(std::move(e));
	}
	// the config: who the pack is, what keys its ids, its mix
	std::string checksum;
	int version = 0;
	bool configured = false;
	for (const auto &e : entries) {
		if (e.type != 1 || e.path != "/config.pinsound") continue;
		std::vector<uint8_t> box(data + base + e.off, data + base + e.off + e.len);
		for (auto &b : box) b ^= key;
		const std::string config = cgc_pinsound_config(box.data(), box.size());
		if (config.empty()) break;
		configured = true;
		for (int c = 0; c < CATEGORIES; c++) { p.gain[c] = c == JINGLE ? -1 : 10; p.duck[c] = 100; }
		for (size_t at = 0; at < config.size(); ) {
			size_t bar = config.find('|', at);
			if (bar == std::string::npos) bar = config.size();
			const std::string item = config.substr(at, bar - at);
			at = bar + 1;
			const size_t s1 = item.find(' '), s2 = s1 == std::string::npos ? s1 : item.find(' ', s1 + 1);
			if (s1 == std::string::npos) continue;
			const std::string word = item.substr(0, s1), rest = item.substr(s1 + 1);
			if (word == "checksum_version") version = std::atoi(rest.c_str());
			else if (word == "checksum") checksum = rest;
			else if (word == "pspack_id") p.id = rest;
			else if (word == "engine") p.engine = rest;
			else if (s2 != std::string::npos && (word == "gain" || word == "ducking" || word == "max")) {
				const int c = category_of(item.substr(s1 + 1, s2 - s1 - 1)), n = std::atoi(item.c_str() + s2 + 1);
				if (c < 0) continue;
				if (word == "gain") p.gain[c] = std::max(0, std::min(20, n));
				else if (word == "ducking") p.duck[c] = std::max(0, std::min(100, n));
				else if (n > 0) p.max[c] = unsigned(n);
			}
		}
		if (p.gain[JINGLE] < 0) p.gain[JINGLE] = p.gain[VOICE];
		p.duck[MUSIC] = 100;
		p.max[MUSIC] = 1;
	}
	const cgc_pinsound_ids ids(checksum, version);
	size_t members = 0, previews = 0;
	for (const auto &e : entries) {
		// /<category>/<id>-<name>/<file>.ogg; the instruction is the id (the manifest's addr) read back
		const size_t slash = e.path.find('/', 1);
		if (e.path[0] != '/' || slash == std::string::npos || e.path.find('/', slash + 1) == std::string::npos) continue;
		if (e.type != 1) { previews += e.type == 2; continue; }
		const uint32_t id = ids.instruction(e.addr);
		if (!id || id >= 0x10000) continue;
		const int cat = category_of(e.path.substr(1, slash - 1));
		cue &c = p.cues[id];
		c.cat = cat < 0 ? SFX : category(cat);
		c.takes.push_back({ uint32_t(base + e.off), uint32_t(e.len), true, e.path });
		members++;
	}
	if (p.cues.empty()) { why = configured ? "none of its members reads as an instruction" : "its config does not open"; return false; }
	note("pack " + p.name + (p.id.empty() ? "" : " (" + p.id + ")") + (p.engine.empty() ? "" : ", engine " + p.engine) + ": " +
		std::to_string(p.cues.size()) + " cues, " + std::to_string(members) + " takes, " + std::to_string(previews) + " previews left alone" +
		(configured ? "" : "; its config does not open: the kit's mix"));
	std::lock_guard<std::mutex> lock(m_lock);
	m_packs.push_back(std::move(p));
	if (m_current < 0 || (!m_packs[size_t(m_current)].engine.empty() && m_packs.back().engine.empty())) m_current = int(m_packs.size()) - 1;
	return true;
}

void cgc_fh2_sound::stop(int cat)
{
	for (auto it = m_voices.begin(); it != m_voices.end(); ) {
		if (cat < 0 || it->cat == cat) { cgc_ogg_close(it->dec); it = m_voices.erase(it); }
		else ++it;
	}
}

bool cgc_fh2_sound::start(unsigned id)
{
	if (m_current < 0) return false;
	pack &p = m_packs[size_t(m_current)];
	auto it = p.cues.find(id);
	if (it == p.cues.end() || it->second.takes.empty()) { if (m_unknown++ < 10) note("cue " + std::to_string(id) + " is not in the pack"); return false; }
	cue &c = it->second;
	const member &m = c.takes[c.next++ % c.takes.size()]; // the takes in turn
	voice v;
	v.cat = c.cat;
	v.id = id;
	v.gain = p.gain[c.cat];
	v.loop = c.cat == MUSIC;
	v.ogg.assign(p.data + m.offset, p.data + m.offset + m.size);
	if (m.masked) for (auto &b : v.ogg) b ^= p.key;
	int channels = 0, rate = 0;
	v.dec = cgc_ogg_open(v.ogg.data(), int(v.ogg.size()), &channels, &rate);
	if (!v.dec || rate <= 0) { if (m_bad++ < 10) note("cue " + std::to_string(id) + ": " + m.path + " does not decode"); cgc_ogg_close(v.dec); return false; }
	v.rate = rate;
	v.started = ++m_serial;
	// a category's limit: the oldest of it gives way (the music bed is one)
	size_t n = 0;
	for (const auto &o : m_voices) if (o.cat == v.cat) n++;
	while (n >= p.max[v.cat]) {
		auto oldest = m_voices.end();
		for (auto o = m_voices.begin(); o != m_voices.end(); ++o)
			if (o->cat == v.cat && (oldest == m_voices.end() || o->started < oldest->started)) oldest = o;
		if (oldest == m_voices.end()) break;
		cgc_ogg_close(oldest->dec);
		m_voices.erase(oldest);
		n--;
	}
	m_voices.push_back(std::move(v));
	m_plays++;
	return true;
}

void cgc_fh2_sound::command(const std::string &raw)
{
	std::string line = raw;
	while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
	if (line.empty()) return;
	std::lock_guard<std::mutex> lock(m_lock);
	if (line[0] == '#') {
		if (line == "#STOPALL") stop(-1);
		else if (line == "#STOPMUSIC") stop(MUSIC);
		else if (line == "#STOPSFX") stop(SFX);
		else if (line == "#STOPVOICE") stop(VOICE);
		else if (line == "#STOPJINGLE") stop(JINGLE);
		else if (line.rfind("#XLVOL", 0) == 0) m_volume = std::max(0, std::min(99, std::atoi(line.c_str() + 6)));
		else if (line == "#SETXL" || line == "#SETWPC89") { // which board the daemon is: whose instructions it plays
			m_wpc89 = line == "#SETWPC89";
			m_wpc_state = 0;
			note(m_wpc89 ? "the classic game's sound bus (WPC89)" : "the game's cues (XL)");
		}
		else if (line.rfind("#LOADPACK", 0) == 0) { // by its pspack_id
			size_t a = 9;
			while (a < line.size() && line[a] == ' ') a++;
			const std::string id = line.substr(a);
			int found = -1;
			for (size_t i = 0; i < m_packs.size(); i++) if (m_packs[i].id == id) found = int(i);
			if (found < 0) note("no pack " + id + " on the stick: still " + (m_current < 0 ? std::string("none") : m_packs[size_t(m_current)].name));
			else if (found != m_current) {
				stop(-1);
				m_current = found;
				note("pack " + m_packs[size_t(found)].name + " loaded");
			}
		}
		return; // #TOKENXL, #GETVERSION: the daemon's business, nothing to play
	}
	char *end = nullptr;
	const unsigned long id = std::strtoul(line.c_str(), &end, 10);
	if (end != line.c_str() && (*end == '\0' || *end == ' ')) start(unsigned(id));
}

void cgc_fh2_sound::wpc(uint8_t b)
{
	std::lock_guard<std::mutex> lock(m_lock);
	m_bus++;
	if (!m_wpc89) return; // the daemon has not been made a WPC89 board: nobody listens
	switch (m_wpc_state) {
	case 1: m_wpc_state = 0; start(0x7a00u | b); return;
	case 2: m_wpc_state = 3; m_wpc_arg = b; return;
	case 3:
		m_wpc_state = 0;
		if (b == uint8_t(~m_wpc_arg)) m_wpc_volume = std::min<int>(31, m_wpc_arg);
		return;
	}
	if (b == 0x7a) m_wpc_state = 1;
	else if (b == 0x79) m_wpc_state = 2;
	else if (b == 0x00) stop(-1);
	else start(b);
}

// Enough decoded frames for `frames` more of output at the voice's rate: false once it has ended
bool cgc_fh2_sound::fill(voice &v, size_t frames)
{
	const uint64_t step = (uint64_t(v.rate) << 16) / RATE;
	const size_t need = size_t((uint64_t(v.pos) + step * frames) >> 16) + 2;
	if (v.have >= need || v.done) return v.have > size_t(v.pos >> 16);
	// drop what is behind, keeping the frame before the position (the interpolation's left side)
	const size_t keep_from = (v.pos >> 16) > 0 ? (v.pos >> 16) - 1 : 0;
	if (keep_from) {
		std::memmove(v.buf.data(), v.buf.data() + 2 * keep_from, (v.have - keep_from) * 4);
		v.have -= keep_from;
		v.pos -= uint32_t(keep_from << 16);
	}
	const size_t want = need - keep_from + 1024;
	if (v.buf.size() < want * 2) v.buf.resize(want * 2);
	while (v.have < want && !v.done) {
		const int got = cgc_ogg_read(v.dec, v.buf.data() + 2 * v.have, int(std::min<size_t>(want - v.have, 4096)));
		if (got > 0) { v.have += size_t(got); continue; }
		if (v.loop && cgc_ogg_rewind(v.dec)) continue;
		v.done = true;
	}
	return v.have > size_t(v.pos >> 16);
}

void cgc_fh2_sound::mix(int16_t *dst, size_t frames)
{
	std::vector<int32_t> acc(frames * 2, 0);
	{
		std::lock_guard<std::mutex> lock(m_lock);
		int duck = 100; // the deepest duck among what sounds over the music
		if (m_current >= 0) for (const auto &v : m_voices) if (v.cat != MUSIC) duck = std::min(duck, m_packs[size_t(m_current)].duck[v.cat]);
		const double level = (m_wpc89 ? m_wpc_volume * WPC_VOLUME : std::min(99, m_volume)) / VOLUME_FULL;
		for (auto it = m_voices.begin(); it != m_voices.end(); ) {
			voice &v = *it;
			const double gain = level * v.gain / 20.0 * (v.cat == MUSIC ? duck / 100.0 : 1.0);
			const int32_t g = int32_t(gain * 65536.0);
			const uint32_t step = uint32_t((uint64_t(v.rate) << 16) / RATE);
			fill(v, frames);
			size_t i = 0;
			for (; i < frames; i++) {
				size_t s = v.pos >> 16;
				if (s + 1 >= v.have) {
					fill(v, frames - i); // may move the buffer up: the position with it
					s = v.pos >> 16;
					if (s >= v.have) break;
				}
				const size_t s2 = std::min(s + 1, v.have - 1);
				const int32_t f = int32_t(v.pos & 0xffff);
				for (int c = 0; c < 2; c++) {
					const int32_t a = v.buf[2 * s + c], b = v.buf[2 * s2 + c];
					acc[2 * i + c] += int32_t((int64_t(a + (((b - a) * f) >> 16)) * g) >> 16);
				}
				v.pos += step;
			}
			if (i < frames && v.done) { cgc_ogg_close(v.dec); it = m_voices.erase(it); }
			else ++it;
		}
	}
	for (size_t k = 0; k < frames * 2; k++) dst[k] = int16_t(std::max(-32768, std::min(32767, acc[k])));
}

std::string cgc_fh2_sound::summary() const
{
	std::lock_guard<std::mutex> lock(m_lock);
	std::string s = "fh2 sound: ";
	if (m_current < 0) s += "no pack";
	else s += m_packs[size_t(m_current)].name + ", " + std::to_string(m_packs[size_t(m_current)].cues.size()) + " cues";
	s += ", " + std::to_string(m_plays) + " played, " + std::to_string(m_unknown) + " not in the pack, " + std::to_string(m_bad) + " not decoded, ";
	s += m_wpc89 ? "WPC89, " + std::to_string(m_bus) + " bus bytes, volume " + std::to_string(m_wpc_volume) : "volume " + std::to_string(m_volume);
	s += ", sounding:";
	for (const auto &v : m_voices) s += " " + std::to_string(v.id) + "(" + NAMES[v.cat] + ")";
	return s;
}
