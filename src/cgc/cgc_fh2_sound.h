// license:BSD-3-Clause

// PinMAME Chicago Gaming subsystem - FunHouse 2.0's PinSound XL board
//
// The game plays no sound itself: it names cues to the PinSound daemon on 127.0.0.1:2222
// (cgc_fh2.cpp), one a line - a bare decimal is a cue to play, #STOPMUSIC / #STOPSFX / #STOPVOICE /
// #STOPJINGLE / #STOPALL stop a category, #XLVOL<n> is the machine's volume (adjustment 19). The
// board plays the cues out of a sound pack on the USB stick (the set's /mnt/*.pspack): a text
// manifest and the members, the whole file XORed with one byte (the first byte against 'P'), each
// member an Ogg Vorbis file at /<category>/<id>-<name>/<file>.ogg. A type-1 member is a take of its
// cue (XORed once more; a cue with several plays them in turn); a type-2 member is the pack
// editor's preview clip of one, stored in the clear, and is never played. They decode as they play
// (stb_vorbis).
//
// The kit carries two packs, and the game says which: #SETXL and #LOADPACK 142142142142 for its
// own (Funhouse_20), #SETWPC89 and #LOADPACK 252dfe06f03b1418 when the player picks the original
// FunHouse (Funhouse_Original, 224 members). A pack's config.pinsound (cgc_pinsound.h) names it
// (pspack_id) and keys its folder ids: an id is the instruction that plays the member - the cue
// number for the kit's game, the Williams sound command for the classic one. In WPC89 mode the
// instructions are the classic board's sound-bus bytes (wpc(): cgc_wpc89's on_sound) as the WPC
// sound board took them: a byte is its own instruction, 7A xx is 0x7A00 + xx, 79 v ~v sets the
// volume (the ROM's 0-31), 00 quiets everything.
//
// The board's own mix, from each pack's config as its author set it: `gain <category> n` (the
// kit's: music 6, sfx 8, voice 19; the classic pack's: voice 17), `ducking <category> n` - the
// share of the music bed kept while that category sounds, the deepest duck winning (the kit's:
// sfx 85, voice 90, jingle 20; the classic's: 90, 85, 5) - and `max <category> n` at once, the
// oldest giving way (both: sfx 3, voice 2). Music is one looping bed. This model's own choices,
// where the config is silent: a category with no gain line takes 10 (the daemon divides by ten),
// jingle its voice's; a voice's level is its gain / 20 times the machine's volume, the classic
// game's 12 (its factory setting) as loud as the kit's 13. The packs' per-cue gains (about 120 in
// the kit's) are not applied.

#pragma once

#include "cgc_fh2_ogg.h"

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>

class cgc_fh2_sound
{
public:
	static constexpr unsigned RATE = 44100; // the mix: 16-bit stereo

	~cgc_fh2_sound();
	// One more pack: its bytes outlive the player. False, with why, when it is not one. The first
	// with no engine of its own (the kit's) is the one playing until the game loads another
	bool open_pack(const uint8_t *data, size_t size, std::string &why);
	// A line the game sent the daemon
	void command(const std::string &line);
	// A byte the classic game's ROM wrote to its sound board
	void wpc(uint8_t command);
	// The next `frames` frames of the mix into dst (16-bit stereo, RATE)
	void mix(int16_t *dst, size_t frames);
	std::string summary() const;
	std::function<void (const std::string &)> log;

private:
	enum category { MUSIC, SFX, VOICE, JINGLE, CATEGORIES };
	struct member { uint32_t offset = 0, size = 0; bool masked = false; std::string path; };
	struct cue { category cat = SFX; std::vector<member> takes; unsigned next = 0; };
	struct pack
	{
		const uint8_t *data = nullptr;
		size_t size = 0;
		uint8_t key = 0;
		std::string name, id, engine; // the manifest's name; the config's pspack_id and engine
		int gain[CATEGORIES] = { 6, 8, 19, 19 };
		int duck[CATEGORIES] = { 100, 85, 90, 20 };
		unsigned max[CATEGORIES] = { 1, 3, 2, 2 };
		std::map<unsigned, cue> cues;
	};
	struct voice
	{
		category cat = SFX;
		unsigned id = 0;
		int gain = 0; // its pack's, out of 20
		std::vector<uint8_t> ogg;
		cgc_ogg *dec = nullptr;
		int rate = RATE;
		bool loop = false;
		uint64_t started = 0;
		// resampling: the decoded frames waiting, the position in them (16.16)
		std::vector<int16_t> buf;
		size_t have = 0;
		uint32_t pos = 0;
		bool done = false;
	};

	mutable std::mutex m_lock;
	std::vector<pack> m_packs;
	int m_current = -1;
	std::vector<voice> m_voices;
	int m_volume = 13;      // #XLVOL, adjustment 19's default
	bool m_wpc89 = false;   // #SETWPC89: the classic game's sound bus is the source
	int m_wpc_volume = 12;  // its 79 v ~v
	int m_wpc_state = 0;    // 0 a command, 1 after 7A, 2 after 79, 3 after 79 v
	uint8_t m_wpc_arg = 0;
	uint64_t m_plays = 0, m_unknown = 0, m_bad = 0, m_serial = 0, m_bus = 0;

	bool start(unsigned id);
	void stop(int cat); // -1: everything
	bool fill(voice &v, size_t frames);
	void note(const std::string &s) const { if (log) log("fh2 sound: " + s); }
};
