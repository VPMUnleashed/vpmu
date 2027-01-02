// license:BSD-3-Clause
//
// The game's sound, as American Pinball's display program plays it: Sound / SoundSet / SoundSequence on Channels and
// ChannelGroups, with a channel's base volume, looping, the queue rule and ducking. The definitions' rules:
//  * pathname: "a.wav" | ["a.wav", "b.wav"] (in turn, a play each) | [["a", "b", "c"]] (one at random)
//  * a style gives channelGroup, loop, duckingRules, and channels their baseVolume; a sound's volume may be above 1.
//    "atten" / "baseAttenuation" steps and "pan": newer display programs' only (1.6B's and 1.7.1's)
//  * queue, the rule when no channel of the group is free: none: the sound is not played (what plays goes on);
//    "first" / "last": it waits for a channel, before / after the others that wait; "force": it takes the group's
//    first channel
//  * duckingRules: [{"target": group, "ducking": 0..1, "duckTime": s, "unduckTime": s}] while the sound plays
//  * SoundSequence: sounds [{"delay": s, "id": sound}]: delay >= 0 counts from the sequence's start; a negative one
//    back from the end of the item before (a music intro, then its loop at -0.04)
//  * setAttribute {"play": true | "<queue rule>"} / {"stop": true} / {"volume": v} on a sound, channel or group
// The levels are the display program's mixer's (SoLoud): a sound in the middle is 0.7071 of its volume each side, and
// the sum is rounded off near full scale, not cut (round_off); then comes the cabinet's volume.
// It mixes 44.1 kHz stereo for PinMAME's sound (mix, from PinMAME's sound thread); the rest runs on the display's.

#ifndef VPMU_PROC_AV_AUDIO_H
#define VPMU_PROC_AV_AUDIO_H

#include "../../../ext/nlohmann/json.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace vpmu_proc {

class av_files;
class av_scene;
using json = nlohmann::ordered_json;

class av_audio {
public:
	static const int rate = 44100;
	using log_fn = std::function<void(const std::string &)>;

	// the channels and groups from the scene's definitions; sounds are read from files' "sounds/". sound_log: a file
	// for a line per sound asked for: played, waiting, not played and why (empty: none). version: as the maker's display
	// program of that version plays them (av_scene.h's k_version_...): 1.6B and 1.7.1 as each other, 1.1.3 its own way
	av_audio(av_files &files, av_scene &scene, log_fn log, const std::string &sound_log, int version);
	~av_audio();
	av_audio(const av_audio &) = delete;
	av_audio &operator=(const av_audio &) = delete;

	// the display's thread: a play/stop/volume/pan for a sound, channel or group; once a tick
	void command(const std::string &id, const json &attrs);
	void update();
	// the game's master volume, 0..1 (the cabinet's ALSA master: its volume buttons); the display's thread
	void set_master(double v);
	// PinMAME's sound thread: frames frames into left and right; false when nothing plays (left and right untouched)
	bool mix(int16_t *left, int16_t *right, int frames);
	std::string describe() const;

private:
	struct impl;
	std::unique_ptr<impl> m;
};

} // namespace vpmu_proc

#endif
